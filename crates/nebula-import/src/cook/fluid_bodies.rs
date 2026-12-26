//! Fluid bodies (audit 03 §5.1, §7.6, §11): each stage's FluidBodies.tsv and its bed depth fields, cooked from the
//! disc's placement tables read the way the game reads them.
//!
//! What is placed. The game makes a zone only from a row of its stage's StageObjInfo table
//! (StageDataHolder::createLocalStageDataHolder, native/petari/src/Game/Scene/StageDataHolder.cpp), at the row's
//! position and rotation (calcPlacementMtx). A scenario's ZoneList only names and numbers zones: a zone it lists that no
//! StageObjInfo row places is never made (EggStarGalaxy's TwinFallLakeZone, §11.4). This module reads StageObjInfo and
//! never ZoneList; `verify_zones` refuses a cook whose bodies come from a zone no StageObjInfo row places.
//!
//! What a body is. A code-drawn body is an actor whose own code is the water: OceanBowl (a disc of radius 100 x
//! scale_x in its up plane), OceanRing and OceanRingAndFlag (a channel along a rail, 1200 wide at point_arg1 12),
//! OceanSphere (radius 100 x scale_x), WaterRoad (a rail road). A placed volume is a WaterCube (a base-origin box,
//! 1000 x scale units, from its origin up), WaterSphere (radius 500 x scale_x) or WaterCylinder (radius 500 x scale_x,
//! height 500 x scale_y) (AreaForm.cpp). A model body is a placed object's model whose materials fluid.tsv lists with
//! the role surface or fall: the rows of one placement and one body label make one body. Every class is the
//! registry's (rule W4): nothing here reads a name to choose one.
//!
//! The depth field (§5.1). A planar body (a bowl, a box, a cylinder, a pool, a river) gets an orthographic map of the
//! bed beneath its surface, from the collision models (KCL) of what the stage places and leaves where it is: a piece that
//! moves (a rail, a turning map part) is no bed, nor is one that some scenario with this water leaves out (Scenes). The depth
//! from the surface down to the highest collision below it, at 25 units a texel, and a coarse level at 8 texels to one (the deepest of
//! its block). A stage's fields are held under 8 MiB on desktop and 2 MiB on mobile: past that the largest field's
//! texel doubles until the stage fits. Depths are u16 in quarter units: 0 is no water there (outside the body, or the
//! bed at or above the surface), 0xFFFF no bed within reach.

use super::fluid_pack::{self, Tier};
use super::{archive, clip, kcl, model_ir, table};
use anyhow::{bail, Context, Result};
use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::fmt::Write as _;
use std::path::Path;
use std::rc::Rc;
use table::{Cell, Kind, TableIr};

/// The registry (data/fluid.tsv).
pub const REGISTRY: &str = include_str!("../../data/fluid.tsv");
/// The stages the game loads (rt_census.rs stage_census).
pub const STAGE_LIST: &str = include_str!("../../data/rt_census_stages.txt");
const RT_STAGES: &str = include_str!("../../data/rt_stages.tsv");
const CENSUS: &str = include_str!("../../data/rt_census.tsv");

/// The census families whose every row the registry lists.
pub const COVERED_FAMILIES: [&str; 3] = ["water", "waterfall or foam", "fire or lava"];

/// Depth field texel, units (§5.1).
pub const DEPTH_TEXEL: f32 = 25.0;
/// Fine texels a coarse texel covers, each way.
pub const COARSE_FACTOR: u32 = 8;
/// A stage's depth fields at most, bytes.
pub const DESKTOP_DEPTH_BYTES: usize = 8 << 20;
pub const MOBILE_DEPTH_BYTES: usize = 2 << 20;
/// No bed within reach.
pub const DEPTH_DEEP: u16 = 0xFFFF;
/// How far below a pool's or river's surface a bed is looked for, units.
const POOL_REACH: f32 = 4000.0;
/// A volume holds a point this far outside it (units): the shoreline's welding slack.
const OWNER_MARGIN: f32 = 25.0;
/// Gravity for falling water, units/s² (100 units a metre).
pub const FALL_GRAVITY: f32 = 981.0;
/// The game's step rate: texture scrolls are per step.
const STEPS_PER_SECOND: f32 = 60.0;

// ---------------------------------------------------------------------------------------------------------------
// Classes, roles, kinds.

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum FluidClass {
    Water,
    Toxic,
    Lava,
    Honey,
    Quicksand,
    Mud,
}

pub const CLASSES: [FluidClass; 6] = [FluidClass::Water, FluidClass::Toxic, FluidClass::Lava, FluidClass::Honey, FluidClass::Quicksand, FluidClass::Mud];

impl FluidClass {
    pub fn name(self) -> &'static str {
        match self {
            FluidClass::Water => "Water",
            FluidClass::Toxic => "Toxic",
            FluidClass::Lava => "Lava",
            FluidClass::Honey => "Honey",
            FluidClass::Quicksand => "Quicksand",
            FluidClass::Mud => "Mud",
        }
    }
    pub fn parse(text: &str) -> Option<FluidClass> {
        CLASSES.into_iter().find(|c| c.name() == text)
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum Role {
    Surface,
    Lod,
    Fall,
    Superseded,
    Twin,
    Warp,
    Bed,
    Mirror,
    Solid,
    Actor,
    NotFluid,
    Unplaced,
}

const ROLES: [(Role, &str); 12] = [
    (Role::Surface, "surface"),
    (Role::Lod, "lod"),
    (Role::Fall, "fall"),
    (Role::Superseded, "superseded"),
    (Role::Twin, "twin"),
    (Role::Warp, "warp"),
    (Role::Bed, "bed"),
    (Role::Mirror, "mirror"),
    (Role::Solid, "solid"),
    (Role::Actor, "actor"),
    (Role::NotFluid, "notfluid"),
    (Role::Unplaced, "unplaced"),
];

impl Role {
    pub fn name(self) -> &'static str {
        ROLES.iter().find(|(r, _)| *r == self).map(|(_, n)| *n).unwrap()
    }
    fn parse(text: &str) -> Option<Role> {
        ROLES.iter().find(|(_, n)| *n == text).map(|(r, _)| *r)
    }
    /// A role whose rows are not fluid at all.
    pub fn is_not_fluid(self) -> bool {
        matches!(self, Role::Solid | Role::NotFluid)
    }
    /// A role whose rows make or shape a body's geometry.
    fn builds(self) -> bool {
        matches!(self, Role::Surface | Role::Lod | Role::Fall)
    }
    /// A role whose rows are a Wii draw the native engine deletes or replaces.
    fn suppressed(self) -> bool {
        matches!(self, Role::Superseded | Role::Twin | Role::Warp | Role::Bed | Role::Mirror)
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum BodyKind {
    Bowl,
    Ring,
    Sphere,
    Road,
    AreaBox,
    AreaSphere,
    AreaCylinder,
    Pool,
    River,
    Tunnel,
    Globe,
    Fall,
}

const KINDS: [(BodyKind, &str); 12] = [
    (BodyKind::Bowl, "Bowl"),
    (BodyKind::Ring, "Ring"),
    (BodyKind::Sphere, "Sphere"),
    (BodyKind::Road, "Road"),
    (BodyKind::AreaBox, "AreaBox"),
    (BodyKind::AreaSphere, "AreaSphere"),
    (BodyKind::AreaCylinder, "AreaCylinder"),
    (BodyKind::Pool, "Pool"),
    (BodyKind::River, "River"),
    (BodyKind::Tunnel, "Tunnel"),
    (BodyKind::Globe, "Globe"),
    (BodyKind::Fall, "Fall"),
];

impl BodyKind {
    pub fn name(self) -> &'static str {
        KINDS.iter().find(|(k, _)| *k == self).map(|(_, n)| *n).unwrap()
    }
    pub fn parse(text: &str) -> Option<BodyKind> {
        KINDS.iter().find(|(_, n)| *n == text).map(|(k, _)| *k)
    }
    /// A body drawn from a model's own mesh.
    fn from_mesh(self) -> bool {
        matches!(self, BodyKind::Pool | BodyKind::River | BodyKind::Tunnel | BodyKind::Globe | BodyKind::Fall)
    }
    /// A body whose code is the water (the actor owns its physics).
    fn code_drawn(self) -> bool {
        matches!(self, BodyKind::Bowl | BodyKind::Ring | BodyKind::Sphere | BodyKind::Road)
    }
    /// A water volume the game's water query reads (WaterAreaHolder, AreaObjUtil).
    pub fn is_physics(self) -> bool {
        matches!(self, BodyKind::Bowl | BodyKind::Ring | BodyKind::Sphere | BodyKind::Road | BodyKind::AreaBox | BodyKind::AreaSphere | BodyKind::AreaCylinder)
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Media.

/// A fluid's optics: index, absorption and scattering per metre (100 units), Henyey-Greenstein g.
#[derive(Debug, PartialEq)]
pub struct Medium {
    pub name: &'static str,
    pub class: FluidClass,
    pub ior: f32,
    pub sigma_a: [f32; 3],
    pub sigma_s: [f32; 3],
    pub g: f32,
    /// Its absorption and scattering take the stage's water clear (rt_stages.tsv): 2200 is these numbers, a clearer
    /// stage's are smaller in proportion.
    pub takes_clarity: bool,
}

/// Pure water's absorption at 600, 550 and 450 nm (Pope and Fry 1997), per metre: red goes first, blue last. The sea's
/// colour comes from this and its depth, never from a tint (the owner: clearer each pass, never bluer).
const PURE_WATER: [f32; 3] = [0.2224, 0.0565, 0.0092];

pub const MEDIA: [Medium; 11] = [
    Medium { name: "sea", class: FluidClass::Water, ior: 1.333, sigma_a: PURE_WATER, sigma_s: [0.010, 0.012, 0.015], g: 0.9, takes_clarity: true },
    Medium { name: "cave_sea", class: FluidClass::Water, ior: 1.333, sigma_a: PURE_WATER, sigma_s: [0.020, 0.025, 0.030], g: 0.9, takes_clarity: true },
    Medium { name: "pool", class: FluidClass::Water, ior: 1.333, sigma_a: PURE_WATER, sigma_s: [0.003, 0.004, 0.005], g: 0.9, takes_clarity: true },
    Medium { name: "spring", class: FluidClass::Water, ior: 1.333, sigma_a: PURE_WATER, sigma_s: [0.003, 0.004, 0.005], g: 0.9, takes_clarity: true },
    Medium { name: "river", class: FluidClass::Water, ior: 1.333, sigma_a: PURE_WATER, sigma_s: [0.020, 0.020, 0.020], g: 0.9, takes_clarity: true },
    Medium { name: "globe", class: FluidClass::Water, ior: 1.333, sigma_a: PURE_WATER, sigma_s: [0.003, 0.004, 0.005], g: 0.9, takes_clarity: true },
    // A swamp that keeps red and blue and takes green: the purple of Bubble Breeze's poison, from its depth.
    Medium { name: "toxic", class: FluidClass::Toxic, ior: 1.34, sigma_a: [1.5, 4.0, 1.2], sigma_s: [6.0, 4.0, 6.0], g: 0.8, takes_clarity: false },
    // Molten rock: opaque in a centimetre; its light is the class's emission, not scattering.
    Medium { name: "lava", class: FluidClass::Lava, ior: 1.6, sigma_a: [1.0e4, 1.0e4, 1.0e4], sigma_s: [0.0, 0.0, 0.0], g: 0.0, takes_clarity: false },
    // Amber: a centimetre keeps 90% of red, 67% of green, 8% of blue.
    Medium { name: "honey", class: FluidClass::Honey, ior: 1.49, sigma_a: [10.0, 40.0, 250.0], sigma_s: [2.0, 2.0, 2.0], g: 0.9, takes_clarity: false },
    Medium { name: "quicksand", class: FluidClass::Quicksand, ior: 1.5, sigma_a: [1.0e4, 1.0e4, 1.0e4], sigma_s: [0.0, 0.0, 0.0], g: 0.0, takes_clarity: false },
    Medium { name: "mud", class: FluidClass::Mud, ior: 1.35, sigma_a: [60.0, 80.0, 100.0], sigma_s: [300.0, 280.0, 250.0], g: 0.7, takes_clarity: false },
];

pub fn medium(name: &str) -> Option<&'static Medium> {
    MEDIA.iter().find(|m| m.name == name)
}

/// The water clear rt_stages.tsv gives a stage (2200 where its row leaves it empty).
pub fn stage_clarity(stage: &str) -> Result<f32> {
    let mut lines = RT_STAGES.lines().filter(|l| !l.starts_with('#') && !l.trim().is_empty());
    let header: Vec<&str> = lines.next().context("rt_stages.tsv without its header")?.split('\t').collect();
    let column = header.iter().position(|h| *h == "water clear").context("rt_stages.tsv has no water clear column")?;
    for line in lines {
        let cells: Vec<&str> = line.split('\t').collect();
        if cells.first() == Some(&stage) {
            let text = cells.get(column).map(|c| c.trim()).unwrap_or("");
            if text.is_empty() {
                return Ok(2200.0);
            }
            let value: f32 = text.parse().with_context(|| format!("rt_stages.tsv {stage}: water clear {text:?}"))?;
            if !(value > 0.0) {
                bail!("rt_stages.tsv {stage}: water clear {value} is not above 0");
            }
            return Ok(value);
        }
    }
    bail!("rt_stages.tsv has no row for {stage}")
}

/// A body's optics per unit: absorption and scattering per metre over 100, a clarity-taking medium's scaled by 2200
/// over the stage's water clear.
pub fn per_unit(m: &Medium, clarity: f32) -> ([f32; 3], [f32; 3]) {
    let scale = if m.takes_clarity { 2200.0 / clarity } else { 1.0 } / 100.0;
    (m.sigma_a.map(|v| v * scale), m.sigma_s.map(|v| v * scale))
}

// ---------------------------------------------------------------------------------------------------------------
// The registry.

#[derive(Clone, Debug)]
pub struct RegistryRow {
    pub line: usize,
    pub model: String,
    pub material: String,
    pub class: Option<FluidClass>,
    pub role: Role,
    pub body: Option<(BodyKind, String)>,
    pub medium: Option<&'static Medium>,
    pub waves: Option<f32>,
    pub note: String,
}

/// ModelIr::falls: each shape of a model that is a fall's body.
pub fn fall_shapes(model: &str, ir: &model_ir::ModelIr) -> Vec<bool> {
    static SHIPPED: std::sync::LazyLock<Registry> = std::sync::LazyLock::new(|| Registry::shipped().expect("data/fluid.tsv"));
    if !SHIPPED.lists_model(model) {
        return Vec::new();
    }
    let body = |material: u32| SHIPPED.lookup(model, &ir.materials.get(material as usize)?.name)?.body.as_ref();
    ir.shapes.iter().map(|s| body(s.material).is_some_and(|b| b.0 == BodyKind::Fall)).collect()
}

/// A name against a pattern: equal, or a pattern ending in * that the name begins with.
fn pattern_matches(pattern: &str, name: &str) -> bool {
    match pattern.strip_suffix('*') {
        Some(prefix) => name.starts_with(prefix),
        None => pattern == name,
    }
}

impl RegistryRow {
    pub fn matches(&self, model: &str, material: &str) -> bool {
        pattern_matches(&self.model, model) && pattern_matches(&self.material, material)
    }
}

/// A fact the registry must keep (audit 03 §2.2, §7.6, §11): model, material, class (None: not a fluid), role, body
/// kind where it is pinned.
pub const PINNED: [(&str, &str, Option<FluidClass>, Role, Option<BodyKind>); 20] = [
    ("heavenlybeachplanetwater", "GxCupMat", None, Role::Solid, None),
    ("oceanringplanet", "Tube2_v", None, Role::Solid, None),
    ("oceanringplanet", "TubuOut_v", None, Role::Solid, None),
    ("lavamazecubeplanet", "TopWaterMat_v", Some(FluidClass::Water), Role::Surface, Some(BodyKind::Pool)),
    ("trialbubblesplanet", "numa_v", Some(FluidClass::Toxic), Role::Surface, Some(BodyKind::Pool)),
    ("peanutmudplanet", "MudMat_v", Some(FluidClass::Mud), Role::Surface, Some(BodyKind::Pool)),
    ("lavahomeplanet", "LavaMat_v", Some(FluidClass::Lava), Role::Surface, Some(BodyKind::Pool)),
    ("honeyqueenplanet", "honey_v", Some(FluidClass::Honey), Role::Surface, Some(BodyKind::Pool)),
    ("sandstreamsmallplanet", "QuickSandMat_v", Some(FluidClass::Quicksand), Role::Surface, Some(BodyKind::River)),
    ("lavatransparentplanet", "FaceMat", Some(FluidClass::Water), Role::Surface, Some(BodyKind::Globe)),
    ("lavatransparentplanet", "BackMat", Some(FluidClass::Water), Role::Warp, Some(BodyKind::Globe)),
    ("mirrormodeltwinfalllake", "mizunaka_renga_v", Some(FluidClass::Water), Role::Mirror, Some(BodyKind::Pool)),
    ("mirrorreflectiontwinfalllake", "MirrorMat_v_x", Some(FluidClass::Water), Role::Mirror, Some(BodyKind::Pool)),
    ("oceanjshapeplanet", "Water00_v", Some(FluidClass::Water), Role::Unplaced, Some(BodyKind::Pool)),
    ("underseatunnelplanet", "WaterFace_v_x", Some(FluidClass::Water), Role::Surface, Some(BodyKind::Tunnel)),
    ("underseatunnelplanet", "WaterBack_v", Some(FluidClass::Water), Role::Twin, Some(BodyKind::Tunnel)),
    ("twinfalllakeplanet", "mizu_shita_v_x", Some(FluidClass::Water), Role::Surface, Some(BodyKind::Pool)),
    ("heavenlybeachplanetwater", "CxSeaMat", Some(FluidClass::Water), Role::Superseded, Some(BodyKind::Bowl)),
    ("heavenlybeachplanetwater", "DxFallMat_v_x", Some(FluidClass::Water), Role::Surface, Some(BodyKind::River)),
    ("heavenlybeachplanetwater", "ExFallMatSplash_v", Some(FluidClass::Water), Role::Fall, Some(BodyKind::Fall)),
];

/// Registry rows for a pair rt_census.tsv does not list: the planar mirror over Beach Bowl's cold lake, which
/// rt_water.tsv names (its line 76) and the census leaves out with the mirror pass's own draws.
pub const NOT_IN_CENSUS: [(&str, &str); 1] = [("mirrorreflectiontwinfalllake", "MirrorMat_v_x")];

/// The census rows (rt_census.tsv): model, material, family.
pub fn census_rows() -> Vec<(&'static str, &'static str, &'static str)> {
    CENSUS
        .lines()
        .filter(|l| !l.starts_with('#') && !l.is_empty())
        .skip(1)
        .filter_map(|l| {
            let mut f = l.split('\t');
            Some((f.next()?, f.next()?, f.next()?))
        })
        .collect()
}

#[derive(Clone, Debug)]
pub struct Registry {
    pub rows: Vec<RegistryRow>,
}

impl Registry {
    /// The shipped registry, parsed and verified.
    pub fn shipped() -> Result<Registry> {
        let r = Registry::parse(REGISTRY)?;
        r.verify()?;
        Ok(r)
    }

    /// A registry's text: every cell checked, nothing defaulted.
    pub fn parse(text: &str) -> Result<Registry> {
        let mut rows = Vec::new();
        let mut header_seen = false;
        for (n, line) in text.lines().enumerate() {
            let number = n + 1;
            if line.starts_with('#') || line.trim().is_empty() {
                continue;
            }
            let cells: Vec<&str> = line.split('\t').collect();
            if !header_seen {
                if cells != ["model", "material", "class", "role", "body", "medium", "waves", "note"] {
                    bail!("fluid.tsv line {number}: the header is not model material class role body medium waves note");
                }
                header_seen = true;
                continue;
            }
            if cells.len() < 7 || cells.len() > 8 {
                bail!("fluid.tsv line {number}: {} cells, not 7 or 8", cells.len());
            }
            let (model, material) = (cells[0].trim(), cells[1].trim());
            if model.is_empty() || material.is_empty() || model != model.to_ascii_lowercase() {
                bail!("fluid.tsv line {number}: a model (lower case, a file stem) and a material are needed");
            }
            let role = Role::parse(cells[3]).with_context(|| format!("fluid.tsv line {number}: role {:?}", cells[3]))?;
            let class = match cells[2] {
                "none" => None,
                c => Some(FluidClass::parse(c).with_context(|| format!("fluid.tsv line {number}: class {c:?} is not one of the six"))?),
            };
            if role.is_not_fluid() != class.is_none() {
                bail!("fluid.tsv line {number}: class none goes with the roles solid and notfluid, and only with them");
            }
            let body = match cells[4] {
                "-" => None,
                b => {
                    let (kind, label) = b.split_once(':').unwrap_or((b, ""));
                    let kind = BodyKind::parse(kind).with_context(|| format!("fluid.tsv line {number}: body {b:?}"))?;
                    Some((kind, label.to_string()))
                }
            };
            let wants_body = !matches!(role, Role::Solid | Role::NotFluid | Role::Actor);
            if wants_body != body.is_some() {
                bail!("fluid.tsv line {number}: role {} {} a body", role.name(), if wants_body { "needs" } else { "takes no" });
            }
            if let Some((kind, _)) = &body {
                let fits = match role {
                    Role::Surface | Role::Unplaced => matches!(kind, BodyKind::Pool | BodyKind::River | BodyKind::Tunnel | BodyKind::Globe),
                    Role::Lod => kind.from_mesh(),
                    Role::Fall => *kind == BodyKind::Fall,
                    Role::Superseded => matches!(kind, BodyKind::Bowl | BodyKind::Ring | BodyKind::Sphere | BodyKind::Fall | BodyKind::River),
                    _ => true,
                };
                if !fits {
                    bail!("fluid.tsv line {number}: role {} cannot have a {} body", role.name(), kind.name());
                }
            }
            let medium = match cells[5] {
                "none" => None,
                m => Some(medium(m).with_context(|| format!("fluid.tsv line {number}: medium {m:?}"))?),
            };
            match (class, medium) {
                (None, None) => {}
                (Some(c), Some(m)) if m.class == c => {}
                (Some(c), Some(m)) => bail!("fluid.tsv line {number}: a {} row with the {} medium {:?}", c.name(), m.class.name(), m.name),
                _ => bail!("fluid.tsv line {number}: a fluid row needs a medium, and only a fluid row has one"),
            }
            let waves = match cells[6] {
                "-" => None,
                w => {
                    let v: f32 = w.parse().with_context(|| format!("fluid.tsv line {number}: waves {w:?}"))?;
                    if !(0.0..=1.0).contains(&v) {
                        bail!("fluid.tsv line {number}: waves {v} is not 0 to 1");
                    }
                    Some(v)
                }
            };
            if waves.is_some() && class != Some(FluidClass::Water) {
                bail!("fluid.tsv line {number}: only water takes the sea's waves");
            }
            rows.push(RegistryRow {
                line: number,
                model: model.to_string(),
                material: material.to_string(),
                class,
                role,
                body,
                medium,
                waves,
                note: cells.get(7).copied().unwrap_or("").to_string(),
            });
        }
        if !header_seen {
            bail!("fluid.tsv has no header");
        }
        Ok(Registry { rows })
    }

    /// The row for a model's material, if one lists it.
    pub fn lookup(&self, model: &str, material: &str) -> Option<&RegistryRow> {
        self.rows.iter().find(|r| r.matches(model, material))
    }

    /// Whether any row names this model.
    pub fn lists_model(&self, model: &str) -> bool {
        self.rows.iter().any(|r| pattern_matches(&r.model, model))
    }

    /// The pinned facts, the census coverage, one row a pair, and no row for a pair the disc does not have.
    pub fn verify(&self) -> Result<()> {
        let mut faults = Vec::new();
        for (model, material, class, role, kind) in PINNED {
            match self.lookup(model, material) {
                None => faults.push(format!("{model} {material}: no row (pinned)")),
                Some(r) => {
                    if r.class != class || r.role != role || (kind.is_some() && r.body.as_ref().map(|b| b.0) != kind) {
                        faults.push(format!(
                            "{model} {material} (line {}): {} {} {}, pinned {} {} {}",
                            r.line,
                            r.class.map_or("none", |c| c.name()),
                            r.role.name(),
                            r.body.as_ref().map_or("-", |b| b.0.name()),
                            class.map_or("none", |c| c.name()),
                            role.name(),
                            kind.map_or("-", |k| k.name())
                        ));
                    }
                }
            }
        }
        let census = census_rows();
        let mut used = vec![false; self.rows.len()];
        for (model, material, family) in &census {
            let hits: Vec<usize> = (0..self.rows.len()).filter(|&i| self.rows[i].matches(model, material)).collect();
            if hits.len() > 1 {
                faults.push(format!("{model} {material}: lines {:?} all match", hits.iter().map(|&i| self.rows[i].line).collect::<Vec<_>>()));
            }
            for &i in &hits {
                used[i] = true;
            }
            if hits.is_empty() && COVERED_FAMILIES.contains(family) {
                faults.push(format!("{model} {material} ({family}): the census family is covered and no row lists it"));
            }
        }
        for (i, r) in self.rows.iter().enumerate() {
            if !used[i] && !NOT_IN_CENSUS.contains(&(r.model.as_str(), r.material.as_str())) {
                faults.push(format!("line {} ({} {}): no census row matches", r.line, r.model, r.material));
            }
        }
        if !faults.is_empty() {
            bail!("fluid.tsv: {}", faults.join("; "));
        }
        Ok(())
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Vectors and the game's matrices.

pub type V3 = [f32; 3];

fn add(a: V3, b: V3) -> V3 {
    [a[0] + b[0], a[1] + b[1], a[2] + b[2]]
}
fn sub(a: V3, b: V3) -> V3 {
    [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
}
fn scale(a: V3, s: f32) -> V3 {
    [a[0] * s, a[1] * s, a[2] * s]
}
fn dot(a: V3, b: V3) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
fn cross(a: V3, b: V3) -> V3 {
    [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
}
fn length(a: V3) -> f32 {
    dot(a, a).sqrt()
}
fn unit(a: V3) -> Option<V3> {
    let l = length(a);
    (l > 1e-12 && l.is_finite()).then(|| scale(a, 1.0 / l))
}

/// A 3x4 matrix as the game's Mtx: m[row][column], column 3 the translation.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Mtx {
    pub m: [[f32; 4]; 3],
}

impl Mtx {
    pub const IDENTITY: Mtx = Mtx { m: [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0]] };

    fn from_rotation(sin: V3, cos: V3, t: V3) -> Mtx {
        let ([sx, sy, sz], [cx, cy, cz]) = (sin, cos);
        Mtx {
            m: [
                [cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx, t[0]],
                [sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx, t[1]],
                [-sy, cy * sx, cy * cx, t[2]],
            ],
        }
    }

    /// MR::makeMtxTR: translation, then rotation Z·Y·X from degrees (actors and zones).
    pub fn tr_degrees(t: V3, r: V3) -> Mtx {
        let rad = r.map(f32::to_radians);
        Mtx::from_rotation(rad.map(f32::sin), rad.map(f32::cos), t)
    }

    /// MR::makeMtxRotate from degrees as an area takes them: each angle cut to the game's 16-bit units first.
    pub fn tr_area(t: V3, r: V3) -> Mtx {
        let rad = r.map(|d| {
            let short = (d * (65536.0 / 360.0)) as i32 as i16;
            f32::from(short) * (std::f32::consts::PI / 32768.0)
        });
        Mtx::from_rotation(rad.map(f32::sin), rad.map(f32::cos), t)
    }

    pub fn scaled(&self, s: V3) -> Mtx {
        let mut out = *self;
        for row in &mut out.m {
            for c in 0..3 {
                row[c] *= s[c];
            }
        }
        out
    }

    pub fn concat(&self, b: &Mtx) -> Mtx {
        let a = &self.m;
        let mut m = [[0.0f32; 4]; 3];
        for (r, row) in m.iter_mut().enumerate() {
            for c in 0..4 {
                row[c] = a[r][0] * b.m[0][c] + a[r][1] * b.m[1][c] + a[r][2] * b.m[2][c] + if c == 3 { a[r][3] } else { 0.0 };
            }
        }
        Mtx { m }
    }

    pub fn point(&self, p: V3) -> V3 {
        let m = &self.m;
        [
            m[0][0] * p[0] + m[0][1] * p[1] + m[0][2] * p[2] + m[0][3],
            m[1][0] * p[0] + m[1][1] * p[1] + m[1][2] * p[2] + m[1][3],
            m[2][0] * p[0] + m[2][1] * p[1] + m[2][2] * p[2] + m[2][3],
        ]
    }

    pub fn column(&self, c: usize) -> V3 {
        [self.m[0][c], self.m[1][c], self.m[2][c]]
    }

    fn from_rows12(r: &[f32; 12]) -> Mtx {
        Mtx { m: [[r[0], r[1], r[2], r[3]], [r[4], r[5], r[6], r[7]], [r[8], r[9], r[10], r[11]]] }
    }

    fn weighted_add(&mut self, b: &Mtx, w: f32) {
        for r in 0..3 {
            for c in 0..4 {
                self.m[r][c] += b.m[r][c] * w;
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Tables.

fn column(t: &TableIr, name: &str) -> Option<usize> {
    let hash = table::column_hash(name);
    t.columns.iter().position(|c| c.hash == hash)
}

fn cell_f32(t: &TableIr, row: usize, name: &str) -> Option<f32> {
    let c = column(t, name)?;
    match (&t.rows[row][c], t.columns[c].kind) {
        (Cell::Bits(b), Kind::Float) => Some(f32::from_bits(*b)),
        (Cell::Bits(b), Kind::Int) => Some(sign(*b, t.columns[c].width) as f32),
        (Cell::Bits(b), Kind::Field) => Some(*b as f32),
        _ => None,
    }
}

fn sign(bits: u32, width: u8) -> i32 {
    let shift = 32 - u32::from(width.clamp(1, 32));
    ((bits << shift) as i32) >> shift
}

fn cell_i32(t: &TableIr, row: usize, name: &str) -> Option<i32> {
    let c = column(t, name)?;
    match (&t.rows[row][c], t.columns[c].kind) {
        (Cell::Bits(b), Kind::Int) => Some(sign(*b, t.columns[c].width)),
        (Cell::Bits(b), Kind::Field) => Some(*b as i32),
        (Cell::Bits(b), Kind::Float) => Some(f32::from_bits(*b) as i32),
        _ => None,
    }
}

fn cell_text(t: &TableIr, row: usize, name: &str) -> Option<String> {
    let c = column(t, name)?;
    match &t.rows[row][c] {
        Cell::Text(bytes) => Some(String::from_utf8_lossy(bytes).into_owned()),
        Cell::Bits(_) => None,
    }
}

fn vec3_of(t: &TableIr, row: usize, prefix: &str, default: f32) -> V3 {
    ["x", "y", "z"].map(|a| cell_f32(t, row, &format!("{prefix}{a}")).unwrap_or(default))
}

// ---------------------------------------------------------------------------------------------------------------
// Sources.

/// A stage or zone archive's tables, by the path inside the archive in lower case ("jmp/placement/common/objinfo").
#[derive(Default, Clone)]
pub struct StageTables {
    pub tables: BTreeMap<String, TableIr>,
}

impl StageTables {
    /// The layers that hold a table of this name under this folder ("placement", "objinfo"): (layer, table).
    fn layered<'a>(&'a self, folder: &str, name: &str) -> Vec<(String, &'a TableIr)> {
        let prefix = format!("jmp/{folder}/");
        let mut out = Vec::new();
        for (path, t) in &self.tables {
            if let Some(rest) = path.strip_prefix(&prefix) {
                if let Some((layer, file)) = rest.split_once('/') {
                    if file == name {
                        out.push((layer.to_string(), t));
                    }
                }
            }
        }
        out
    }
}

/// One material's triangles in a model's rest pose, with their texture coordinates (coordinate 0).
#[derive(Clone, Debug, Default)]
pub struct MaterialMesh {
    pub name: String,
    pub triangles: Vec<[V3; 3]>,
    pub uvs: Vec<[[f32; 2]; 3]>,
}

/// A placed object's archive as the cook needs it.
#[derive(Clone, Debug, Default)]
pub struct ObjectData {
    /// Every model file in the archive, by its lower-case stem.
    pub model_files: BTreeSet<String>,
    /// The meshes of the models the registry lists, by stem.
    pub meshes: BTreeMap<String, Vec<MaterialMesh>>,
    /// Its collision (`<name>.kcl`), in model space.
    pub collision: Vec<[V3; 3]>,
    /// A material's texture scroll from the archive's texture animations: (du, dv) per game step.
    pub scrolls: BTreeMap<String, [f32; 2]>,
}

pub trait FluidSource {
    /// StageData/<name>.arc's tables, or None where the disc has no such archive.
    fn stage(&mut self, name: &str) -> Result<Option<Rc<StageTables>>>;
    /// A stage's scenarios (StageData/<name>Scenario.arc, or <name>/<name>Scenario.arc: ScenarioData.bcsv), a row each; None
    /// where the disc has none: then every layer counts as there at once.
    fn scenarios(&mut self, _stage: &str) -> Result<Option<Rc<TableIr>>> {
        Ok(None)
    }
    /// ObjectData/<name>.arc, or None where the disc has no such archive.
    fn object(&mut self, name: &str, registry: &Registry) -> Result<Option<Rc<ObjectData>>>;
}

/// A model's materials as meshes in its rest pose (joints composed; envelopes through their inverse binds).
pub fn meshes_of(ir: &model_ir::ModelIr) -> Result<Vec<MaterialMesh>> {
    let none = u32::MAX;
    let mut worlds: Vec<Option<Mtx>> = vec![None; ir.joints.len()];
    fn world(ir: &model_ir::ModelIr, j: usize, worlds: &mut Vec<Option<Mtx>>, depth: usize) -> Result<Mtx> {
        if let Some(m) = worlds[j] {
            return Ok(m);
        }
        if depth > ir.joints.len() {
            bail!("a joint hierarchy with a loop");
        }
        let joint = &ir.joints[j];
        let r = joint.rotation;
        let local = Mtx::from_rotation(r.map(f32::sin), r.map(f32::cos), joint.translation).scaled(joint.scale);
        let m = if joint.parent == u32::MAX || joint.parent as usize >= ir.joints.len() {
            local
        } else {
            world(ir, joint.parent as usize, worlds, depth + 1)?.concat(&local)
        };
        worlds[j] = Some(m);
        Ok(m)
    }
    for j in 0..ir.joints.len() {
        world(ir, j, &mut worlds, 0)?;
    }
    let worlds: Vec<Mtx> = worlds.into_iter().map(|m| m.unwrap()).collect();
    let draw = |index: u32| -> Mtx {
        match ir.draw_matrices.get(index as usize) {
            Some(&(0, j)) => worlds.get(j as usize).copied().unwrap_or(Mtx::IDENTITY),
            Some(&(_, e)) => {
                let mut m = Mtx { m: [[0.0; 4]; 3] };
                for &(j, w) in ir.envelopes.get(e as usize).map(Vec::as_slice).unwrap_or(&[]) {
                    let (Some(jw), Some(ib)) = (worlds.get(j as usize), ir.inverse_binds.get(j as usize)) else { continue };
                    m.weighted_add(&jw.concat(&Mtx::from_rows12(ib)), w);
                }
                m
            }
            None => Mtx::IDENTITY,
        }
    };
    let mut by_name: BTreeMap<String, MaterialMesh> = BTreeMap::new();
    let mut order: Vec<String> = Vec::new();
    for shape in &ir.shapes {
        let Some(material) = ir.materials.get(shape.material as usize) else { continue };
        let entry = by_name.entry(material.name.clone()).or_insert_with(|| {
            order.push(material.name.clone());
            MaterialMesh { name: material.name.clone(), ..Default::default() }
        });
        let mut table: Vec<u32> = Vec::new();
        for group in &shape.groups {
            // A use table's 0xFFFF keeps the group before's entry.
            for (k, &u) in group.use_table.iter().enumerate() {
                if k >= table.len() {
                    table.resize(k + 1, none);
                }
                if u != none {
                    table[k] = u;
                }
            }
            let skinned = group.attributes & model_ir::ATTR_MATRIX != 0;
            let corner = |i: u32| -> ([f32; 3], [f32; 2]) {
                let c = &group.corners[i as usize];
                let slot = if skinned { c.matrix as usize } else { 0 };
                let m = table.get(slot).copied().filter(|&u| u != none).map(draw).unwrap_or(Mtx::IDENTITY);
                let p = ir.arrays.positions.get(c.position as usize).copied().unwrap_or([0.0; 3]);
                (m.point(p), ir.arrays.coord(0, c.coord_at(0)))
            };
            for tri in group.indices.chunks_exact(3) {
                let (a, b, c) = (corner(tri[0]), corner(tri[1]), corner(tri[2]));
                entry.triangles.push([a.0, b.0, c.0]);
                entry.uvs.push([a.1, b.1, c.1]);
            }
        }
    }
    Ok(order.into_iter().map(|n| by_name.remove(&n).unwrap()).collect())
}

/// A collision model's triangles, from its prisms (kcl.rs: a corner, the face normal, the edges' outward normals and
/// the height to the far edge).
pub fn collision_triangles(ncol: &kcl::Ncol) -> Vec<[V3; 3]> {
    let mut out = Vec::with_capacity(ncol.prisms.len());
    for p in &ncol.prisms {
        let get = |i: u32, from: &Vec<V3>| from.get(i as usize).copied();
        let (Some(a), Some(face), Some(e1), Some(e2), Some(e3)) =
            (get(p.position, &ncol.positions), get(p.normal, &ncol.normals), get(p.edges[0], &ncol.normals), get(p.edges[1], &ncol.normals), get(p.edges[2], &ncol.normals))
        else {
            continue;
        };
        // b - a runs along face x edge2, c - a along edge1 x face; each reaches the far edge at the prism's height.
        let (to_b, to_c) = (cross(face, e2), cross(e1, face));
        let (db, dc) = (dot(to_b, e3), dot(to_c, e3));
        if db.abs() < 1e-9 || dc.abs() < 1e-9 || !p.height.is_finite() {
            continue;
        }
        out.push([a, add(a, scale(to_b, p.height / db)), add(a, scale(to_c, p.height / dc))]);
    }
    out
}

/// A texture animation's scroll per material: the slope of each texture matrix's translation tracks, per game step.
pub fn scrolls_of(c: &clip::ClipIr) -> BTreeMap<String, [f32; 2]> {
    let mut out = BTreeMap::new();
    if c.kind != clip::KIND_TEXTURE_MATRICES {
        return out;
    }
    let slope = |t: &clip::Track| -> f32 {
        if t.count < 2 {
            return 0.0;
        }
        let at = |k: u32| -> Option<(f32, f32)> {
            let i = (t.at + k * u32::from(t.stride)) as usize;
            Some((*c.values.get(i)?, *c.values.get(i + 1)?))
        };
        match (at(0), at(t.count - 1)) {
            (Some((t0, v0)), Some((t1, v1))) if t1 > t0 => (v1 - v0) / (t1 - t0),
            _ => 0.0,
        }
    };
    for (m, target) in c.targets.iter().enumerate() {
        let (Some(u), Some(v)) = (c.tracks.get(m * 5 + 3), c.tracks.get(m * 5 + 4)) else { continue };
        let name = String::from_utf8_lossy(&target.name).into_owned();
        let s = [slope(u), slope(v)];
        let e = out.entry(name).or_insert([0.0f32; 2]);
        if s[0].hypot(s[1]) > e[0].hypot(e[1]) {
            *e = s;
        }
    }
    out
}

/// The disc's archives through a partition's reader.
pub struct DiscSource<'a> {
    list: &'a [super::PakFile],
    files: HashMap<String, usize>,
    read: &'a mut dyn FnMut(&super::PakFile) -> Result<Vec<u8>>,
    stages: HashMap<String, Option<Rc<StageTables>>>,
    objects: HashMap<String, Option<Rc<ObjectData>>>,
}

impl<'a> DiscSource<'a> {
    pub fn new(list: &'a [super::PakFile], read: &'a mut dyn FnMut(&super::PakFile) -> Result<Vec<u8>>) -> Self {
        let files = list.iter().enumerate().map(|(i, f)| (f.path.trim_start_matches('/').to_ascii_lowercase(), i)).collect();
        DiscSource { list, files, read, stages: HashMap::new(), objects: HashMap::new() }
    }

    fn members(&mut self, path: &str) -> Result<Option<Vec<archive::Member>>> {
        let Some(&index) = self.files.get(&path.to_ascii_lowercase()) else { return Ok(None) };
        let mut bytes = (self.read)(&self.list[index]).with_context(|| path.to_string())?;
        if archive::is_compressed(&bytes) {
            bytes = archive::expand(&bytes).with_context(|| path.to_string())?;
        }
        if !archive::is_archive(&bytes) {
            bail!("{path} is not an archive");
        }
        Ok(Some(archive::members(&bytes).with_context(|| path.to_string())?))
    }
}

impl FluidSource for DiscSource<'_> {
    fn stage(&mut self, name: &str) -> Result<Option<Rc<StageTables>>> {
        let key = name.to_ascii_lowercase();
        if let Some(s) = self.stages.get(&key) {
            return Ok(s.clone());
        }
        let out = match self.members(&format!("StageData/{name}.arc"))? {
            None => None,
            Some(members) => {
                let mut tables = BTreeMap::new();
                for m in members {
                    let path = m.path.to_ascii_lowercase();
                    if !path.starts_with("jmp/") {
                        continue;
                    }
                    if let Some(t) = TableIr::from_bcsv(&m.bytes).with_context(|| format!("{name}: {}", m.path))? {
                        tables.insert(path, t);
                    }
                }
                Some(Rc::new(StageTables { tables }))
            }
        };
        self.stages.insert(key, out.clone());
        Ok(out)
    }

    fn scenarios(&mut self, stage: &str) -> Result<Option<Rc<TableIr>>> {
        for path in [format!("StageData/{stage}/{stage}Scenario.arc"), format!("StageData/{stage}Scenario.arc")] {
            let Some(members) = self.members(&path)? else { continue };
            let table = members.iter().find(|m| m.path.trim_start_matches('/').eq_ignore_ascii_case("scenariodata.bcsv"));
            let Some(table) = table else { bail!("{path} has no ScenarioData.bcsv") };
            return Ok(TableIr::from_bcsv(&table.bytes).with_context(|| path.clone())?.map(Rc::new));
        }
        Ok(None)
    }

    fn object(&mut self, name: &str, registry: &Registry) -> Result<Option<Rc<ObjectData>>> {
        let key = name.to_ascii_lowercase();
        if let Some(o) = self.objects.get(&key) {
            return Ok(o.clone());
        }
        let out = match self.members(&format!("ObjectData/{name}.arc"))? {
            None => None,
            Some(members) => {
                let mut data = ObjectData::default();
                for m in &members {
                    let file = m.path.rsplit('/').next().unwrap_or(&m.path).to_ascii_lowercase();
                    let Some((stem, ext)) = file.rsplit_once('.') else { continue };
                    match ext {
                        "bdl" | "bmd" => {
                            data.model_files.insert(stem.to_string());
                            if registry.lists_model(stem) {
                                let ir = model_ir::read_shapes_only(&m.bytes, model_ir::Source::of(&m.bytes))
                                    .with_context(|| format!("{name}: {}", m.path))?;
                                data.meshes.insert(stem.to_string(), meshes_of(&ir).with_context(|| format!("{name}: {}", m.path))?);
                            }
                        }
                        "kcl" if stem == key => {
                            let ncol = kcl::Ncol::from_disc(&m.bytes).with_context(|| format!("{name}: {}", m.path))?;
                            data.collision = collision_triangles(&ncol);
                        }
                        "btk" => {
                            let c = clip::read(&m.bytes).with_context(|| format!("{name}: {}", m.path))?;
                            for (material, s) in scrolls_of(&c) {
                                let e = data.scrolls.entry(material).or_insert([0.0; 2]);
                                if s[0].hypot(s[1]) > e[0].hypot(e[1]) {
                                    *e = s;
                                }
                            }
                        }
                        _ => {}
                    }
                }
                Some(Rc::new(data))
            }
        };
        self.objects.insert(key, out.clone());
        Ok(out)
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Placement.

/// A zone as a StageObjInfo row places it (the stage itself: its own name, layer common, the identity).
#[derive(Clone, Debug)]
pub struct ZonePlacement {
    pub name: String,
    pub layer: String,
    pub l_id: i32,
    pub mtx: Mtx,
    pub is_stage: bool,
}

/// The zones a stage makes: itself, then one per row of its StageObjInfo tables (every layer), in table order.
pub fn placed_zones(stage: &str, tables: &StageTables) -> Vec<ZonePlacement> {
    let mut out = vec![ZonePlacement { name: stage.to_string(), layer: "common".into(), l_id: -1, mtx: Mtx::IDENTITY, is_stage: true }];
    for (layer, t) in tables.layered("placement", "stageobjinfo") {
        for row in 0..t.rows.len() {
            let Some(name) = cell_text(t, row, "name") else { continue };
            let mtx = Mtx::tr_degrees(vec3_of(t, row, "pos_", 0.0), vec3_of(t, row, "dir_", 0.0));
            out.push(ZonePlacement { name, layer: layer.clone(), l_id: cell_i32(t, row, "l_id").unwrap_or(-1), mtx, is_stage: false });
        }
    }
    out
}

/// Which layers are there together: a stage's scenarios, each the layers it sets of every zone (the game's rule,
/// ScenarioDataParser.cpp getCurrentScenarioLayers: the column of the zone's name, its bit n the layer after Common by n + 1;
/// Common is always there). With no scenario table, one scenario with every layer.
pub struct Scenes {
    /// By scenario, by zone: the zone's layers as bits of `fluid_pack::layer_index`; 0 where the zone itself is not placed.
    masks: Vec<Vec<u32>>,
}

impl Scenes {
    pub fn new(zones: &[ZonePlacement], table: Option<&TableIr>) -> Scenes {
        let Some(t) = table.filter(|t| !t.rows.is_empty()) else { return Scenes { masks: vec![vec![u32::MAX; zones.len()]] } };
        let of = |row: usize, name: &str| 1 | (cell_i32(t, row, name).unwrap_or(0) as u32) << 1;
        let has = |mask: u32, layer: &str| fluid_pack::layer_index(layer).is_some_and(|l| mask >> l & 1 != 0);
        let masks = (0..t.rows.len().min(64))
            .map(|row| {
                let stage = of(row, &zones[0].name);
                zones.iter().map(|z| if z.is_stage { stage } else if has(stage, &z.layer) { of(row, &z.name) } else { 0 }).collect()
            })
            .collect();
        Scenes { masks }
    }
    /// The scenarios that place this layer of this zone, a bit each.
    pub fn live(&self, zone: usize, layer: &str) -> u64 {
        let Some(l) = fluid_pack::layer_index(layer) else { return 0 };
        self.masks.iter().enumerate().fold(0, |m, (i, zones)| m | u64::from(zones[zone] >> l & 1) << i)
    }
    fn all(&self) -> u64 {
        u64::MAX >> (64 - self.masks.len())
    }
}

/// A placed object's collision as a bed may take it.
struct BedPiece {
    live: u64,
    triangles: Vec<[V3; 3]>,
}

/// One placed row of a zone's tables.
#[derive(Clone, Debug)]
pub struct Placement {
    pub zone: usize,
    pub layer: String,
    pub table: &'static str,
    pub name: String,
    pub l_id: i32,
    /// Zone matrix x the row's translation and rotation (the actor's base matrix, without scale).
    pub mtx: Mtx,
    pub scale: V3,
    pub args: [i32; 8],
    pub path_id: i32,
    /// It leaves its place: it has a rail, or is a map part that turns (MapPartsInfo's RotateSpeed).
    pub moves: bool,
}

/// The dome objects whose model is chosen by Obj_arg0 (AstroMapObjFunction::getModelName): dome 1..6 by its table,
/// a later dome by its number.
const DOME_MODELS: [(&str, [&str; 6]); 4] = [
    ("AstroDome", ["AstroDomeObservatory", "AstroDomeWell", "AstroDomeKitchen", "AstroDomeBedRoom", "AstroDomeMachine", "AstroDomeTower"]),
    ("AstroDomeSky", ["AstroDomeSkyA", "AstroDomeSkyB", "AstroDomeSkyC", "AstroDomeSkyA", "AstroDomeSkyB", "AstroDomeSkyC"]),
    (
        "AstroDomeEntrance",
        ["AstroDomeEntranceObservatory", "AstroDomeEntranceWell", "AstroDomeEntranceKitchen", "AstroDomeEntranceBedRoom", "AstroDomeEntranceMachine", "AstroDomeEntranceTower"],
    ),
    ("AstroStarPlate", ["AstroStarPlateObservatory", "AstroStarPlateWell", "AstroStarPlateKitchen", "AstroStarPlateBedRoom", "AstroStarPlateMachine", "AstroStarPlateTower"]),
];

/// Models an actor's code makes beside its own (each a sub-model's archive too): the owner, the model's archive, and
/// where the game puts it. `None`: on the owner's own placement (a PartsModel with no joint takes its host's position,
/// rotation and scale: OtaKing.cpp's OtaKingMagma). `Some(name)`: at the stage's named position (KoopaParts.cpp's
/// createKoopaBattleMapPlanet: MR::resetPosition by GeneralPos PosName, scale 1).
const CODE_MODELS: [(&str, &str, Option<&str>); 6] = [
    ("OtaKing", "OtaKingMagma", None),
    ("KoopaVs1", "KoopaBattleMapPlanet", Some("惑星中心")),
    ("KoopaVs2", "KoopaBattleMapPlanetVs2", Some("惑星中心")),
    ("KoopaVs3", "KoopaBattleMapPlanetVs3Lv1", Some("惑星中心")),
    ("KoopaVs3", "KoopaBattleMapPlanetVs3Lv2", Some("惑星Ｌｖ２")),
    ("KoopaVs3", "KoopaBattleMapPlanetVs3Lv3", Some("惑星Ｌｖ３")),
];

/// The archive a placed object draws: a dome object's by its number, else its own name.
fn model_archive(p: &Placement) -> String {
    match DOME_MODELS.iter().find(|(n, _)| *n == p.name) {
        Some((n, table)) => match p.args[0] {
            id @ 1..=6 => table[id as usize - 1].to_string(),
            id => format!("{n}{id}"),
        },
        None => p.name.clone(),
    }
}

/// The first GeneralPos row of that PosName in the game's order (the stage's own layers, then each zone's: the
/// NamePosHolder's table order), through its zone's matrix.
fn named_position(zones: &[ZonePlacement], tables: &[Rc<StageTables>], name: &str) -> Option<Mtx> {
    for (z, t) in zones.iter().zip(tables) {
        for (_, g) in t.layered("generalpos", "generalposinfo") {
            for row in 0..g.rows.len() {
                if cell_text(g, row, "PosName").as_deref() == Some(name) {
                    return Some(z.mtx.concat(&Mtx::tr_degrees(vec3_of(g, row, "pos_", 0.0), vec3_of(g, row, "dir_", 0.0))));
                }
            }
        }
    }
    None
}

/// The placements of the models the stage's actors make in code (CODE_MODELS), each named by its archive.
fn code_made(placements: &[Placement], zones: &[ZonePlacement], tables: &[Rc<StageTables>]) -> Result<Vec<Placement>> {
    let mut out = Vec::new();
    for p in placements {
        for (owner, model, at) in CODE_MODELS {
            if p.name != owner {
                continue;
            }
            let (mtx, scale) = match at {
                None => (p.mtx, p.scale),
                Some(pos) => {
                    let m = named_position(zones, tables, pos).with_context(|| format!("{owner} makes {model} at the named position {pos}, which the stage lacks"))?;
                    (m, [1.0; 3])
                }
            };
            out.push(Placement { name: model.to_string(), table: "code", mtx, scale, args: [-1; 8], path_id: -1, moves: false, ..p.clone() });
        }
    }
    Ok(out)
}

const OBJECT_TABLES: [(&str, &str); 3] = [("placement", "objinfo"), ("mapparts", "mappartsinfo"), ("childobj", "childobjinfo")];

/// A map part that turns by itself: a speed set and not the tables' "none" (-1).
fn turns(t: &TableIr, row: usize) -> bool {
    let speed = cell_f32(t, row, "RotateSpeed").or_else(|| cell_i32(t, row, "RotateSpeed").map(|v| v as f32));
    speed.is_some_and(|v| v != 0.0 && v != -1.0)
}

fn placements_of(zone: usize, z: &ZonePlacement, tables: &StageTables) -> Vec<Placement> {
    let mut out = Vec::new();
    let mut take = |folder: &str, file: &'static str, area: bool| {
        for (layer, t) in tables.layered(folder, file) {
            for row in 0..t.rows.len() {
                let Some(name) = cell_text(t, row, "name") else { continue };
                let (pos, rot) = (vec3_of(t, row, "pos_", 0.0), vec3_of(t, row, "dir_", 0.0));
                let local = if area { Mtx::tr_area(pos, rot) } else { Mtx::tr_degrees(pos, rot) };
                let mut args = [-1i32; 8];
                for (k, a) in args.iter_mut().enumerate() {
                    *a = cell_i32(t, row, &format!("Obj_arg{k}")).unwrap_or(-1);
                }
                out.push(Placement {
                    zone,
                    layer: layer.clone(),
                    table: file,
                    name,
                    l_id: cell_i32(t, row, "l_id").unwrap_or(-1),
                    mtx: z.mtx.concat(&local),
                    scale: vec3_of(t, row, "scale_", 1.0),
                    args,
                    path_id: cell_i32(t, row, "CommonPath_ID").unwrap_or(-1),
                    moves: cell_i32(t, row, "CommonPath_ID").unwrap_or(-1) >= 0 || turns(t, row),
                });
            }
        }
    };
    for (folder, file) in OBJECT_TABLES {
        take(folder, file, false);
    }
    take("placement", "areaobjinfo", true);
    out
}

/// A rail point: its three Bezier points (the point, then its two controls) in stage space, and its arguments.
#[derive(Clone, Debug, PartialEq)]
pub struct RailPoint {
    pub points: [V3; 3],
    pub args: [i32; 8],
}

#[derive(Clone, Debug, PartialEq)]
pub struct Rail {
    pub closed: bool,
    pub points: Vec<RailPoint>,
}

/// The rail CommonPathInfo names by l_id (StageDataHolder::getCommonPathPointInfo), through the zone's matrix.
fn rail_of(tables: &StageTables, zone: &Mtx, path_id: i32) -> Option<Rail> {
    let info = tables.tables.get("jmp/path/commonpathinfo")?;
    let index = (0..info.rows.len()).find(|&r| cell_i32(info, r, "l_id") == Some(path_id))?;
    let points = tables.tables.get(&format!("jmp/path/commonpathpointinfo.{index}"))?;
    let closed = cell_text(info, index, "closed").as_deref() == Some("CLOSE");
    let mut out = Vec::with_capacity(points.rows.len());
    for r in 0..points.rows.len() {
        let mut args = [-1i32; 8];
        for (k, a) in args.iter_mut().enumerate() {
            *a = cell_i32(points, r, &format!("point_arg{k}")).unwrap_or(-1);
        }
        let p = |n: u32| zone.point(vec3_of(points, r, &format!("pnt{n}_"), 0.0));
        out.push(RailPoint { points: [p(0), p(1), p(2)], args });
    }
    Some(Rail { closed, points: out })
}

// ---------------------------------------------------------------------------------------------------------------
// Bodies.

/// A waterfall's ribbon inputs (§6.1): the lip's two ends, the drop and width along it, and its flow.
#[derive(Clone, Debug, PartialEq)]
pub struct FallDesc {
    pub lip: [V3; 2],
    pub drop: f32,
    pub width: f32,
    /// The water's speed at the lip, units/s: the scroll's speed in world units, 0 where the sheet has no scroll.
    pub v0: f32,
    /// The scroll per game step in texture units (du, dv).
    pub scroll: [f32; 2],
    /// The fall's way down: its placement's -up (the stage's gravity there), unit.
    pub down: V3,
}

#[derive(Clone, Debug)]
pub struct Body {
    pub kind: BodyKind,
    pub label: String,
    pub class: FluidClass,
    pub medium: &'static Medium,
    pub waves: f32,
    pub zone: usize,
    pub layer: String,
    pub object: String,
    pub l_id: i32,
    /// The models whose meshes are the body (a lower-detail model only where the body has no other).
    pub model: String,
    /// Its lower-detail models: the same body drawn at distance.
    pub lods: Vec<String>,
    pub origin: V3,
    /// Side, up, front.
    pub axes: [V3; 3],
    /// Half side, height or radius, half front, by kind (see the TSV's header).
    pub size: V3,
    pub rail: Option<Rail>,
    pub triangles: u32,
    pub area: f32,
    /// The physics volumes that hold it (indices of bodies); a code-drawn or area body holds itself.
    pub physics: Vec<usize>,
    pub icestep: bool,
    pub fall: Option<FallDesc>,
    /// Its mesh in stage space, for the depth field and the physics links (not written).
    pub mesh: Vec<[V3; 3]>,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Suppressed {
    pub zone: usize,
    pub layer: String,
    pub object: String,
    pub l_id: i32,
    pub model: String,
    pub material: String,
    pub role: Role,
    pub by: String,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Emitter {
    pub zone: usize,
    pub layer: String,
    pub object: String,
    pub l_id: i32,
    pub origin: V3,
}

#[derive(Clone, Debug)]
pub struct DepthField {
    pub body: usize,
    pub texel: f32,
    pub origin: V3,
    pub axis_u: V3,
    pub axis_v: V3,
    pub up: V3,
    pub width: u32,
    pub height: u32,
    pub fine: Vec<u16>,
    pub coarse_width: u32,
    pub coarse_height: u32,
    pub coarse: Vec<u16>,
}

impl DepthField {
    pub fn bytes(&self) -> usize {
        2 * (self.fine.len() + self.coarse.len())
    }
}

#[derive(Clone, Debug)]
pub struct StageFluids {
    pub stage: String,
    pub clarity: f32,
    pub zones: Vec<ZonePlacement>,
    pub bodies: Vec<Body>,
    pub suppressed: Vec<Suppressed>,
    pub emitters: Vec<Emitter>,
    /// Every model file a placed object's archive holds (lower-case stems).
    pub reached: BTreeSet<String>,
    pub depth_desktop: Vec<DepthField>,
    pub depth_mobile: Vec<DepthField>,
}

impl StageFluids {
    pub fn count(&self, kind: BodyKind) -> usize {
        self.bodies.iter().filter(|b| b.kind == kind).count()
    }
    pub fn zone_names(&self) -> BTreeSet<String> {
        self.bodies.iter().map(|b| self.zones[b.zone].name.clone()).collect()
    }
}

/// Objects that are water emitters of the fall and drip system (§6.4), not bodies.
pub const EMITTERS: [&str; 9] =
    ["WaterfallS", "WaterfallL", "ForestWaterfallS", "ForestWaterfallL", "TwinFallLakeWaterFall", "InvisibleWaterfall", "InvisibleWaterfallTwinFallLake", "WaterDropTop", "WaterDropBottom"];
/// Objects of the Wii's planar mirror (H5): deleted, a body's interface reflects (§11.4).
pub const MIRROR_OBJECTS: [&str; 2] = ["MirrorReflectionTwinFallLake", "MirrorModelTwinFallLake"];
/// The item that turns Mario to Ice Mario, whose IceStep tiles lie on water (§11.4).
pub const ICE_ITEM: &str = "MorphItemNeoIce";
/// Two parts of a fall's mesh whose bounds stand nearer than this (units; Mario stands some 160) are one sheet.
const SHEET_GAP: f32 = 20.0;
/// Water falls where its sheet stands steeper than 45 degrees: its normal's part along up under this.
const FALL_SLOPE: f32 = 0.7;

/// A placed object's sub-models (createSubModel's suffixes, the LOD models): what its archive holds of its own.
const MODEL_SUFFIXES: [&str; 6] = ["", "water", "low", "middle", "indirect", "bloom"];
const SUFFIX_NAMES: [&str; 6] = ["", "Water", "Low", "Middle", "Indirect", "Bloom"];

/// A frame from a mesh: up is its area-weighted normal (a closed or two-sided mesh whose normals cancel takes the
/// placement's up), side and front the extents' axes about it.
fn mesh_frame(mesh: &[[V3; 3]], fallback_up: V3) -> ([V3; 3], f32) {
    let mut n = [0.0f32; 3];
    let mut area = 0.0f32;
    for t in mesh {
        let c = cross(sub(t[1], t[0]), sub(t[2], t[0]));
        area += 0.5 * length(c);
        // Faces turned against the placement's up count as up: a sheet's two sides share one normal.
        n = add(n, if dot(c, fallback_up) < 0.0 { scale(c, -1.0) } else { c });
    }
    // Sum of cross products is twice the area where every face agrees: under a quarter of that, no one up.
    let up = if length(n) > 0.25 * 2.0 * area { unit(n).unwrap_or(fallback_up) } else { fallback_up };
    let side = unit(cross(up, if up[2].abs() < 0.9 { [0.0, 0.0, 1.0] } else { [1.0, 0.0, 0.0] })).unwrap_or([1.0, 0.0, 0.0]);
    let front = cross(side, up);
    ([side, up, front], area)
}

/// The bounds of points in a frame: (low, high) per axis.
fn bounds_in(points: impl Iterator<Item = V3>, origin: V3, axes: &[V3; 3]) -> (V3, V3) {
    let mut low = [f32::MAX; 3];
    let mut high = [f32::MIN; 3];
    for p in points {
        let d = sub(p, origin);
        for a in 0..3 {
            let v = dot(d, axes[a]);
            low[a] = low[a].min(v);
            high[a] = high[a].max(v);
        }
    }
    (low, high)
}

/// The world length of a unit of texture u and v over a mesh, area-weighted.
fn uv_scale(tris: &[[V3; 3]], uvs: &[[[f32; 2]; 3]]) -> [f32; 2] {
    let (mut lu, mut lv, mut w) = (0.0f32, 0.0f32, 0.0f32);
    for (t, uv) in tris.iter().zip(uvs) {
        let (e1, e2) = (sub(t[1], t[0]), sub(t[2], t[0]));
        let (du1, dv1, du2, dv2) = (uv[1][0] - uv[0][0], uv[1][1] - uv[0][1], uv[2][0] - uv[0][0], uv[2][1] - uv[0][1]);
        let det = du1 * dv2 - du2 * dv1;
        let area = 0.5 * length(cross(e1, e2));
        if det.abs() < 1e-12 || area <= 0.0 {
            continue;
        }
        let dpdu = scale(sub(scale(e1, dv2), scale(e2, dv1)), 1.0 / det);
        let dpdv = scale(sub(scale(e2, du1), scale(e1, du2)), 1.0 / det);
        lu += length(dpdu) * area;
        lv += length(dpdv) * area;
        w += area;
    }
    if w > 0.0 { [lu / w, lv / w] } else { [0.0, 0.0] }
}

/// Whether a triangle falls: it stands steeper than FALL_SLOPE.
fn falls(t: &[V3; 3], up: V3) -> bool {
    let n = cross(sub(t[1], t[0]), sub(t[2], t[0]));
    dot(n, up).abs() < FALL_SLOPE * length(n)
}

/// Twice the area of a mesh's triangles that fall, and of all.
fn falling_area(mesh: &[[V3; 3]], up: V3) -> (f32, f32) {
    mesh.iter().fold((0.0, 0.0), |(steep, all), t| {
        let a = length(cross(sub(t[1], t[0]), sub(t[2], t[0])));
        (steep + if falls(t, up) { a } else { 0.0 }, all + a)
    })
}

/// The separate sheets of a fall's mesh, as the numbers of their triangles, the largest first: one material often draws
/// several falls (Beach Bowl's upper and lower ones, the two of its cold lake), and each has a lip of its own. Triangles
/// that share a corner are one sheet; so are sheets whose bounds meet (two layers of one fall, a strip beside another).
/// Water that lies level (the cup between Beach Bowl's two, the skirt where a fall lands) falls nowhere: it joins no two
/// sheets, is the nearest one's, and counts for no sheet's size.
pub fn sheets_of(mesh: &[[V3; 3]], up: V3) -> Vec<Vec<usize>> {
    fn root(of: &mut [usize], mut i: usize) -> usize {
        while of[i] != i {
            of[i] = of[of[i]];
            i = of[i];
        }
        i
    }
    // Where nothing falls it is one sheet of level water.
    let steep: Vec<bool> = if mesh.iter().any(|t| falls(t, up)) { mesh.iter().map(|t| falls(t, up)).collect() } else { vec![true; mesh.len()] };
    let mut of: Vec<usize> = (0..mesh.len()).collect();
    let mut first: BTreeMap<[i64; 3], usize> = BTreeMap::new();
    for (i, t) in mesh.iter().enumerate().filter(|(i, _)| steep[*i]) {
        for p in t {
            let j = *first.entry(p.map(|c| c.round() as i64)).or_insert(i);
            let (a, b) = (root(&mut of, i), root(&mut of, j));
            of[a.max(b)] = a.min(b);
        }
    }
    let mut parts: BTreeMap<usize, Vec<usize>> = BTreeMap::new();
    for i in (0..mesh.len()).filter(|&i| steep[i]) {
        parts.entry(root(&mut of, i)).or_default().push(i);
    }
    let side = unit(cross(up, if up[2].abs() < 0.9 { [0.0, 0.0, 1.0] } else { [1.0, 0.0, 0.0] })).unwrap_or([1.0, 0.0, 0.0]);
    let axes = [side, up, cross(side, up)];
    let bounds = |of: &[usize]| bounds_in(of.iter().flat_map(|&i| mesh[i]), [0.0; 3], &axes);
    let mut sheets: Vec<(Vec<usize>, (V3, V3))> = parts.into_values().map(|p| { let b = bounds(&p); (p, b) }).collect();
    // How far apart two bounds stand: 0 where they meet. Bounds that meet are joined until none do, then each level part
    // with the nearest.
    let apart = |a: &(V3, V3), b: &(V3, V3)| length([0, 1, 2].map(|k| (a.0[k] - b.1[k]).max(b.0[k] - a.1[k]).max(0.0)));
    loop {
        let mut pair: Option<(usize, usize, f32)> = None;
        for i in 0..sheets.len() {
            for j in i + 1..sheets.len() {
                let level = [i, j].iter().any(|&k| sheets[k].1 .1[1] - sheets[k].1 .0[1] <= SHEET_GAP);
                let far = apart(&sheets[i].1, &sheets[j].1);
                if (far <= SHEET_GAP || level) && pair.map_or(true, |(_, _, best)| far < best) {
                    pair = Some((i, j, far));
                }
            }
        }
        let Some((i, j, _)) = pair else { break };
        let (more, _) = sheets.swap_remove(j);
        sheets[i].0.extend(more);
        sheets[i].1 = bounds(&sheets[i].0);
    }
    for i in (0..mesh.len()).filter(|&i| !steep[i]) {
        let b = bounds(&[i]);
        let nearest = sheets.iter_mut().min_by(|x, y| apart(&x.1, &b).total_cmp(&apart(&y.1, &b)));
        nearest.expect("a steep triangle is in a sheet").0.push(i);
    }
    for (s, _) in &mut sheets {
        s.sort_unstable();
    }
    let area = |of: &[usize]| of.iter().map(|&i| falling_area(&mesh[i..=i], up).0).sum::<f32>();
    sheets.sort_by(|a, b| area(&b.0).total_cmp(&area(&a.0)).then(a.0[0].cmp(&b.0[0])));
    sheets.into_iter().map(|(p, _)| p).collect()
}

/// A fall's ribbon inputs from its sheet: down is the placement's -up, the lip the sheet's topmost band.
fn fall_of(mesh: &[[V3; 3]], uvs: &[[[f32; 2]; 3]], up: V3, scroll: [f32; 2]) -> Option<FallDesc> {
    let points: Vec<V3> = mesh.iter().flatten().copied().collect();
    let top = points.iter().map(|p| dot(*p, up)).fold(f32::MIN, f32::max);
    let bottom = points.iter().map(|p| dot(*p, up)).fold(f32::MAX, f32::min);
    if !(top > bottom) {
        return None;
    }
    let drop = top - bottom;
    // The lip: points within 2% of the drop (at least 5 units) of the top; its ends are the two farthest apart. A lip is
    // wider than the band is high: where one corner stands over the rest (Beach Bowl's lower fall, 57 units), the band
    // doubles until it is, to a quarter of the drop at most.
    let mut band = (0.02 * drop).max(5.0);
    let (a, b, far) = loop {
        let lip_points: Vec<V3> = points.iter().copied().filter(|p| dot(*p, up) >= top - band).collect();
        let (mut a, mut b, mut far) = (lip_points[0], lip_points[0], 0.0f32);
        for &p in &lip_points {
            for &q in &lip_points {
                let d = length(sub(p, q));
                if d > far {
                    (a, b, far) = (p, q, d);
                }
            }
            if lip_points.len() > 2048 {
                break;
            }
        }
        if far > band || 2.0 * band > 0.25 * drop {
            break (a, b, far);
        }
        band *= 2.0;
    };
    let per_unit = uv_scale(mesh, uvs);
    let v0 = ((scroll[0] * per_unit[0]).powi(2) + (scroll[1] * per_unit[1]).powi(2)).sqrt() * STEPS_PER_SECOND;
    Some(FallDesc { lip: [a, b], drop, width: far, v0, scroll, down: scale(up, -1.0) })
}

/// Whether a physics body holds a point (with OWNER_MARGIN slack).
fn holds(b: &Body, p: V3) -> bool {
    let d = sub(p, b.origin);
    let local = [dot(d, b.axes[0]), dot(d, b.axes[1]), dot(d, b.axes[2])];
    let m = OWNER_MARGIN;
    match b.kind {
        BodyKind::Bowl => length(d) <= b.size[0] + m && local[1] <= m,
        BodyKind::Sphere | BodyKind::AreaSphere => length(d) <= b.size[0] + m,
        BodyKind::AreaBox => local[0].abs() <= b.size[0] + m && local[1] >= -m && local[1] <= b.size[1] + m && local[2].abs() <= b.size[2] + m,
        BodyKind::AreaCylinder => local[1] >= -m && local[1] <= b.size[1] + m && (local[0] * local[0] + local[2] * local[2]).sqrt() <= b.size[0] + m,
        BodyKind::Ring | BodyKind::Road => b.rail.as_ref().is_some_and(|r| {
            let width = |pt: &RailPoint| if pt.args[1] > 0 { 1200.0 * pt.args[1] as f32 / 12.0 } else { 1200.0 };
            r.points.windows(2).any(|w| segment_distance(p, w[0].points[0], w[1].points[0]) <= width(&w[0]).max(width(&w[1])) + m)
        }),
        _ => false,
    }
}

fn segment_distance(p: V3, a: V3, b: V3) -> f32 {
    let ab = sub(b, a);
    let t = (dot(sub(p, a), ab) / dot(ab, ab).max(1e-12)).clamp(0.0, 1.0);
    length(sub(p, add(a, scale(ab, t))))
}

/// The code-drawn and area bodies a placement makes (None: it makes none).
fn code_body(p: &Placement, tables: &StageTables, zone: &ZonePlacement, clarity_medium: &'static Medium) -> Result<Option<Body>> {
    let axes = [p.mtx.column(0), p.mtx.column(1), p.mtx.column(2)].map(|a| unit(a).unwrap_or(a));
    let origin = p.mtx.column(3);
    let (kind, size, rail) = match (p.table, p.name.as_str()) {
        ("areaobjinfo", "WaterCube") => (BodyKind::AreaBox, [500.0 * p.scale[0], 1000.0 * p.scale[1], 500.0 * p.scale[2]], None),
        ("areaobjinfo", "WaterSphere") => (BodyKind::AreaSphere, [500.0 * p.scale[0]; 3], None),
        ("areaobjinfo", "WaterCylinder") => (BodyKind::AreaCylinder, [500.0 * p.scale[0], 500.0 * p.scale[1], 500.0 * p.scale[0]], None),
        ("areaobjinfo", _) => return Ok(None),
        (_, "OceanBowl") => (BodyKind::Bowl, [100.0 * p.scale[0]; 3], None),
        (_, "OceanSphere") => (BodyKind::Sphere, [100.0 * p.scale[0]; 3], None),
        (_, "OceanRing" | "OceanRingAndFlag" | "WaterRoad") => {
            let rail = rail_of(tables, &zone.mtx, p.path_id)
                .with_context(|| format!("{} (l_id {}) in {}: its CommonPath_ID {} names no rail", p.name, p.l_id, zone.name, p.path_id))?;
            if rail.points.len() < 2 {
                bail!("{} (l_id {}) in {}: its rail has {} point(s)", p.name, p.l_id, zone.name, rail.points.len());
            }
            let kind = if p.name == "WaterRoad" { BodyKind::Road } else { BodyKind::Ring };
            (kind, [1200.0, 1200.0, 1200.0], Some(rail))
        }
        _ => return Ok(None),
    };
    Ok(Some(Body {
        kind,
        label: String::new(),
        class: FluidClass::Water,
        medium: clarity_medium,
        waves: 1.0,
        zone: p.zone,
        layer: p.layer.clone(),
        object: p.name.clone(),
        l_id: p.l_id,
        model: "-".into(),
        lods: Vec::new(),
        origin,
        axes,
        size,
        rail,
        triangles: 0,
        area: 0.0,
        physics: Vec::new(),
        icestep: false,
        fall: None,
        mesh: Vec::new(),
    }))
}

/// One stage's bodies: its own tables and every zone its StageObjInfo places.
/// An archive a stage asks for that the disc does not carry (a trimmed or damaged copy of it).
#[derive(Debug)]
pub struct NotOnDisc {
    /// Its path in the file table: StageData/<name>.arc.
    pub path: String,
}

impl std::fmt::Display for NotOnDisc {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        write!(f, "{} is not on the disc", self.path)
    }
}

impl std::error::Error for NotOnDisc {}

pub fn cook_stage(source: &mut dyn FluidSource, registry: &Registry, stage: &str) -> Result<StageFluids> {
    let clarity = stage_clarity(stage)?;
    let missing = |name: &str| NotOnDisc { path: format!("StageData/{name}.arc") };
    let own = source.stage(stage)?.ok_or_else(|| missing(stage))?;
    let zones = placed_zones(stage, &own);
    let mut placements = Vec::new();
    let mut zone_tables: Vec<Rc<StageTables>> = Vec::new();
    for (i, z) in zones.iter().enumerate() {
        let tables = if z.is_stage { own.clone() } else { source.stage(&z.name)?.ok_or_else(|| missing(&z.name))? };
        placements.extend(placements_of(i, z, &tables));
        zone_tables.push(tables);
    }
    let made = code_made(&placements, &zones, &zone_tables)?;
    placements.extend(made);
    let sea = medium("sea").unwrap();
    let mut out = StageFluids {
        stage: stage.to_string(),
        clarity,
        zones: zones.clone(),
        bodies: Vec::new(),
        suppressed: Vec::new(),
        emitters: Vec::new(),
        reached: BTreeSet::new(),
        depth_desktop: Vec::new(),
        depth_mobile: Vec::new(),
    };
    let ice_zones: BTreeSet<usize> = placements.iter().filter(|p| p.name == ICE_ITEM).map(|p| p.zone).collect();
    let scenes = Scenes::new(&zones, source.scenarios(stage)?.as_deref());
    let mut collision: Vec<BedPiece> = Vec::new();
    for p in &placements {
        let z = &zones[p.zone];
        if let Some(b) = code_body(p, &zone_tables[p.zone], z, sea)? {
            out.bodies.push(b);
            continue;
        }
        if p.table == "areaobjinfo" {
            continue;
        }
        if EMITTERS.contains(&p.name.as_str()) {
            out.emitters.push(Emitter { zone: p.zone, layer: p.layer.clone(), object: p.name.clone(), l_id: p.l_id, origin: p.mtx.column(3) });
        }
        if MIRROR_OBJECTS.contains(&p.name.as_str()) {
            out.suppressed.push(Suppressed {
                zone: p.zone,
                layer: p.layer.clone(),
                object: p.name.clone(),
                l_id: p.l_id,
                model: p.name.to_ascii_lowercase(),
                material: "*".into(),
                role: Role::Mirror,
                by: "Pool:lake".into(),
            });
        }
        // The object's own archive, and each sub-model's (createSubModel loads ObjectData/<name><suffix>.arc).
        let mut archives: Vec<(String, Rc<ObjectData>)> = Vec::new();
        for suffix in MODEL_SUFFIXES {
            let name = format!("{}{}", model_archive(p), SUFFIX_NAMES[MODEL_SUFFIXES.iter().position(|s| *s == suffix).unwrap()]);
            if let Some(d) = source.object(&name, registry)? {
                archives.push((suffix.to_string(), d));
            }
        }
        if archives.is_empty() {
            continue;
        }
        for (_, d) in &archives {
            out.reached.extend(d.model_files.iter().cloned());
        }
        let world = p.mtx.scaled(p.scale);
        if let Some((_, own)) = archives.iter().find(|(s, _)| s.is_empty()) {
            if !p.moves && !own.collision.is_empty() {
                collision.push(BedPiece { live: scenes.live(p.zone, &p.layer), triangles: own.collision.iter().map(|t| t.map(|v| world.point(v))).collect() });
            }
        }
        // This placement's model bodies: (label) -> (kind, class, medium, waves, surface triangles, lod triangles, uvs, model, scroll)
        struct Group {
            kind: BodyKind,
            class: FluidClass,
            medium: &'static Medium,
            waves: f32,
            main: Vec<[V3; 3]>,
            main_uv: Vec<[[f32; 2]; 3]>,
            lod: Vec<[V3; 3]>,
            lod_uv: Vec<[[f32; 2]; 3]>,
            models: BTreeSet<String>,
            lod_models: BTreeSet<String>,
            scroll: [f32; 2],
        }
        let mut groups: BTreeMap<String, Group> = BTreeMap::new();
        let base = model_archive(p).to_ascii_lowercase();
        for suffix in MODEL_SUFFIXES {
            let stem = format!("{base}{suffix}");
            let Some((meshes, data)) = archives.iter().find_map(|(_, d)| d.meshes.get(&stem).map(|m| (m, d))) else { continue };
            for mm in meshes {
                let Some(row) = registry.lookup(&stem, &mm.name) else { continue };
                let (kind, label) = row.body.clone().unwrap_or((BodyKind::Pool, String::new()));
                let key = if label.is_empty() { kind.name().to_string() } else { format!("{}:{label}", kind.name()) };
                match row.role {
                    Role::Unplaced => bail!("{stage}: {} (l_id {}) in {} places {stem}, which fluid.tsv line {} says no stage places", p.name, p.l_id, z.name, row.line),
                    r if r.suppressed() => out.suppressed.push(Suppressed {
                        zone: p.zone,
                        layer: p.layer.clone(),
                        object: p.name.clone(),
                        l_id: p.l_id,
                        model: stem.clone(),
                        material: mm.name.clone(),
                        role: r,
                        by: key,
                    }),
                    r if r.builds() => {
                        let class = row.class.unwrap();
                        let g = groups.entry(key.clone()).or_insert_with(|| Group {
                            kind,
                            class,
                            medium: row.medium.unwrap(),
                            waves: row.waves.unwrap_or(0.0),
                            main: Vec::new(),
                            main_uv: Vec::new(),
                            lod: Vec::new(),
                            lod_uv: Vec::new(),
                            models: BTreeSet::new(),
                            lod_models: BTreeSet::new(),
                            scroll: [0.0; 2],
                        });
                        if g.class != class || g.kind != kind {
                            bail!("{stage}: {stem} {}: fluid.tsv line {} puts body {key} in two classes or kinds", mm.name, row.line);
                        }
                        let tris = mm.triangles.iter().map(|t| t.map(|v| world.point(v)));
                        if r == Role::Lod {
                            g.lod.extend(tris);
                            g.lod_uv.extend(mm.uvs.iter().copied());
                            g.lod_models.insert(stem.clone());
                        } else {
                            g.main.extend(tris);
                            g.main_uv.extend(mm.uvs.iter().copied());
                            g.waves = g.waves.max(row.waves.unwrap_or(0.0));
                            if let Some(s) = data.scrolls.get(&mm.name) {
                                if s[0].hypot(s[1]) > g.scroll[0].hypot(g.scroll[1]) {
                                    g.scroll = *s;
                                }
                            }
                        }
                        if r != Role::Lod {
                            g.models.insert(stem.clone());
                        }
                    }
                    _ => {}
                }
            }
        }
        for (key, g) in groups {
            let (mesh, uvs, models, lods) =
                if g.main.is_empty() { (g.lod, g.lod_uv, g.lod_models, BTreeSet::new()) } else { (g.main, g.main_uv, g.models, g.lod_models) };
            if mesh.is_empty() {
                continue;
            }
            let up = unit(p.mtx.column(1)).unwrap_or([0.0, 1.0, 0.0]);
            let label = key.split_once(':').map(|(_, l)| l.to_string()).unwrap_or_default();
            if g.kind == BodyKind::Fall {
                let (steep, all) = falling_area(&mesh, up);
                if steep < 0.5 * all {
                    let share = 100.0 * steep / all.max(f32::MIN_POSITIVE);
                    bail!("{stage}: {key} is called a fall, and {share:.0}% of its mesh falls: its rows name level water (fluid.tsv)");
                }
            }
            // A fall is a body a sheet, each with its own lip; any other mesh is one body.
            let sheets = if g.kind == BodyKind::Fall { sheets_of(&mesh, up) } else { vec![(0..mesh.len()).collect()] };
            for (nth, of) in sheets.iter().enumerate() {
                let mesh: Vec<[V3; 3]> = of.iter().map(|&i| mesh[i]).collect();
                let uvs: Vec<[[f32; 2]; 3]> = of.iter().filter_map(|&i| uvs.get(i).copied()).collect();
                let (axes, area) = mesh_frame(&mesh, up);
                let centre = {
                    let (low, high) = bounds_in(mesh.iter().flatten().copied(), [0.0; 3], &axes);
                    let c = scale(add(low, high), 0.5);
                    add(add(scale(axes[0], c[0]), scale(axes[1], c[1])), scale(axes[2], c[2]))
                };
                let (low, high) = bounds_in(mesh.iter().flatten().copied(), centre, &axes);
                let fall = if g.kind == BodyKind::Fall { fall_of(&mesh, &uvs, up, g.scroll) } else { None };
                out.bodies.push(Body {
                    kind: g.kind,
                    label: if nth == 0 { label.clone() } else { format!("{label}.{}", nth + 1) },
                    class: g.class,
                    medium: g.medium,
                    waves: g.waves,
                    zone: p.zone,
                    layer: p.layer.clone(),
                    object: p.name.clone(),
                    l_id: p.l_id,
                    model: models.iter().cloned().collect::<Vec<_>>().join(","),
                    lods: lods.iter().cloned().collect(),
                    origin: centre,
                    axes,
                    size: [0.5 * (high[0] - low[0]), 0.5 * (high[1] - low[1]), 0.5 * (high[2] - low[2])],
                    rail: None,
                    triangles: mesh.len() as u32,
                    area,
                    physics: Vec::new(),
                    icestep: false,
                    fall,
                    mesh,
                });
            }
        }
    }
    // A superseded mesh names the code body that replaces it: that body must be in the stage.
    for s in &out.suppressed {
        if s.role == Role::Superseded {
            let kind = BodyKind::parse(s.by.split(':').next().unwrap()).unwrap();
            if kind.code_drawn() && out.count(kind) == 0 {
                bail!("{stage}: {} {} is superseded by a {} body, and the stage places none", s.model, s.material, kind.name());
            }
        }
    }
    // Physics links and IceStep hosts.
    let physics: Vec<usize> = (0..out.bodies.len()).filter(|&i| out.bodies[i].kind.is_physics()).collect();
    for i in 0..out.bodies.len() {
        let links: Vec<usize> = if out.bodies[i].kind.is_physics() {
            vec![i]
        } else {
            let b = &out.bodies[i];
            let samples: Vec<V3> = b.mesh.iter().flatten().step_by((b.mesh.len() * 3 / 512).max(1)).copied().collect();
            physics.iter().copied().filter(|&o| samples.iter().any(|&p| holds(&out.bodies[o], p))).collect()
        };
        let b = &mut out.bodies[i];
        b.physics = links;
        b.icestep = b.class == FluidClass::Water && b.kind != BodyKind::Fall && ice_zones.contains(&b.zone);
    }
    let (desktop, mobile) = depth_fields(&out.bodies, &scenes, &collision)?;
    out.depth_desktop = desktop;
    out.depth_mobile = mobile;
    Ok(out)
}

/// Every body's zone is the stage or a zone a StageObjInfo row of the stage places (the game's rule): a cook that took
/// its zones from anywhere else (a scenario's ZoneList) is refused.
pub fn verify_zones(source: &mut dyn FluidSource, fluids: &StageFluids) -> Result<()> {
    let own = source.stage(&fluids.stage)?.with_context(|| format!("StageData/{}.arc is not on the disc", fluids.stage))?;
    let placed: BTreeSet<String> = placed_zones(&fluids.stage, &own).into_iter().map(|z| z.name.to_ascii_lowercase()).collect();
    for name in fluids.zone_names() {
        if !placed.contains(&name.to_ascii_lowercase()) {
            bail!("{}: bodies from {name}, which no StageObjInfo row of the stage places (a ZoneList names zones; it places none)", fluids.stage);
        }
    }
    Ok(())
}

// ---------------------------------------------------------------------------------------------------------------
// Depth fields.

/// A planar body's field frame: origin (the footprint's low corner on the surface), u, v, up, the footprint's size,
/// how far below the surface a bed is looked for, and whether the surface is the body's mesh (else its plane).
#[derive(Clone, Copy)]
struct Frame {
    origin: V3,
    u: V3,
    v: V3,
    up: V3,
    size: [f32; 2],
    reach: f32,
    surface_mesh: bool,
}

fn frame_of(b: &Body) -> Option<Frame> {
    let [side, up, front] = b.axes;
    match b.kind {
        BodyKind::Bowl => Some(Frame {
            origin: sub(b.origin, add(scale(side, b.size[0]), scale(front, b.size[0]))),
            u: side,
            v: front,
            up,
            size: [2.0 * b.size[0]; 2],
            reach: b.size[0],
            surface_mesh: false,
        }),
        BodyKind::AreaBox => Some(Frame {
            origin: add(sub(b.origin, add(scale(side, b.size[0]), scale(front, b.size[2]))), scale(up, b.size[1])),
            u: side,
            v: front,
            up,
            size: [2.0 * b.size[0], 2.0 * b.size[2]],
            reach: b.size[1],
            surface_mesh: false,
        }),
        BodyKind::AreaCylinder => Some(Frame {
            origin: add(sub(b.origin, add(scale(side, b.size[0]), scale(front, b.size[0]))), scale(up, b.size[1])),
            u: side,
            v: front,
            up,
            size: [2.0 * b.size[0]; 2],
            reach: b.size[1],
            surface_mesh: false,
        }),
        BodyKind::Pool | BodyKind::River if !b.mesh.is_empty() => Some(Frame {
            origin: add(sub(b.origin, add(scale(side, b.size[0]), scale(front, b.size[2]))), scale(up, b.size[1])),
            u: side,
            v: front,
            up,
            size: [2.0 * b.size[0], 2.0 * b.size[2]],
            reach: POOL_REACH,
            surface_mesh: true,
        }),
        _ => None,
    }
}

fn grid(size: f32, texel: f32) -> u32 {
    ((size / texel).ceil() as u32).max(1)
}

fn field_bytes(f: &Frame, texel: f32) -> usize {
    let (w, h) = (grid(f.size[0], texel), grid(f.size[1], texel));
    2 * (w as usize * h as usize + (w.div_ceil(COARSE_FACTOR) * h.div_ceil(COARSE_FACTOR)) as usize)
}

/// The texel each field takes under a cap: 25 units, the largest field's doubled until the stage fits.
fn texels_under(frames: &[Frame], cap: usize) -> Result<Vec<f32>> {
    let mut texels = vec![DEPTH_TEXEL; frames.len()];
    loop {
        let sizes: Vec<usize> = frames.iter().zip(&texels).map(|(f, &t)| field_bytes(f, t)).collect();
        if sizes.iter().sum::<usize>() <= cap {
            return Ok(texels);
        }
        let largest = (0..sizes.len()).max_by_key(|&i| sizes[i]).unwrap();
        if texels[largest] > 1.0e6 {
            bail!("depth fields cannot fit {cap} bytes");
        }
        texels[largest] *= 2.0;
    }
}

/// Barycentric raster of a triangle in (u, v) texel space: calls back with each covered texel and the height there.
fn raster(tri: [[f32; 3]; 3], w: u32, h: u32, mut put: impl FnMut(usize, f32)) {
    let [a, b, c] = tri;
    let area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]);
    if area.abs() < 1e-9 {
        return;
    }
    let x0 = a[0].min(b[0]).min(c[0]).floor().max(0.0) as i64;
    let x1 = (a[0].max(b[0]).max(c[0]).ceil() as i64).min(w as i64 - 1);
    let y0 = a[1].min(b[1]).min(c[1]).floor().max(0.0) as i64;
    let y1 = (a[1].max(b[1]).max(c[1]).ceil() as i64).min(h as i64 - 1);
    for y in y0..=y1 {
        for x in x0..=x1 {
            let (px, py) = (x as f32 + 0.5, y as f32 + 0.5);
            let w0 = ((b[0] - px) * (c[1] - py) - (c[0] - px) * (b[1] - py)) / area;
            let w1 = ((c[0] - px) * (a[1] - py) - (a[0] - px) * (c[1] - py)) / area;
            let w2 = 1.0 - w0 - w1;
            if w0 >= -1e-6 && w1 >= -1e-6 && w2 >= -1e-6 {
                put(y as usize * w as usize + x as usize, w0 * a[2] + w1 * b[2] + w2 * c[2]);
            }
        }
    }
}

fn bake(b: &Body, f: &Frame, texel: f32, index: usize, scenes: &Scenes, collision: &[BedPiece]) -> DepthField {
    let (w, h) = (grid(f.size[0], texel), grid(f.size[1], texel));
    let to_grid = |p: V3| -> [f32; 3] {
        let d = sub(p, f.origin);
        [dot(d, f.u) / texel, dot(d, f.v) / texel, dot(d, f.up)]
    };
    let n = w as usize * h as usize;
    // The surface's height per texel (relative to the frame's origin plane), and where the body has water at all.
    let mut surface = vec![f32::NAN; n];
    if f.surface_mesh {
        for t in &b.mesh {
            raster(t.map(to_grid), w, h, |i, z| {
                if surface[i].is_nan() || z > surface[i] {
                    surface[i] = z;
                }
            });
        }
    } else {
        for y in 0..h {
            for x in 0..w {
                let (pu, pv) = ((x as f32 + 0.5) * texel, (y as f32 + 0.5) * texel);
                let inside = match b.kind {
                    BodyKind::Bowl | BodyKind::AreaCylinder => {
                        let r = 0.5 * f.size[0];
                        (pu - r).powi(2) + (pv - r).powi(2) <= r * r
                    }
                    _ => true,
                };
                if inside {
                    surface[y as usize * w as usize + x as usize] = 0.0;
                }
            }
        }
    }
    let mut bed = vec![f32::NAN; n];
    // The scenarios with this water in them (all, for water no scenario places): what is missing from one of them is no bed.
    let here = Some(scenes.live(b.zone, &b.layer)).filter(|&l| l != 0).unwrap_or(scenes.all());
    for t in collision.iter().filter(|c| here & !c.live == 0).flat_map(|c| &c.triangles) {
        let g = t.map(to_grid);
        let (lo, hi) = (g[0][2].min(g[1][2]).min(g[2][2]), g[0][2].max(g[1][2]).max(g[2][2]));
        if hi < -f.reach - 1.0 || lo > f.size[0].max(f.size[1]) + f.reach {
            continue;
        }
        raster(g, w, h, |i, z| {
            let s = surface[i];
            if !s.is_nan() && z <= s + 0.5 && z >= s - f.reach && (bed[i].is_nan() || z > bed[i]) {
                bed[i] = z;
            }
        });
    }
    let fine: Vec<u16> = (0..n)
        .map(|i| {
            if surface[i].is_nan() {
                0
            } else if bed[i].is_nan() {
                DEPTH_DEEP
            } else {
                ((surface[i] - bed[i]).max(0.0) * 4.0).round().min(f32::from(DEPTH_DEEP - 1)) as u16
            }
        })
        .collect();
    let (cw, ch) = (w.div_ceil(COARSE_FACTOR), h.div_ceil(COARSE_FACTOR));
    let mut coarse = vec![0u16; cw as usize * ch as usize];
    for y in 0..h {
        for x in 0..w {
            let c = (y / COARSE_FACTOR) as usize * cw as usize + (x / COARSE_FACTOR) as usize;
            coarse[c] = coarse[c].max(fine[y as usize * w as usize + x as usize]);
        }
    }
    DepthField { body: index, texel, origin: f.origin, axis_u: f.u, axis_v: f.v, up: f.up, width: w, height: h, fine, coarse_width: cw, coarse_height: ch, coarse }
}

fn depth_fields(bodies: &[Body], scenes: &Scenes, collision: &[BedPiece]) -> Result<(Vec<DepthField>, Vec<DepthField>)> {
    let frames: Vec<(usize, Frame)> = bodies.iter().enumerate().filter_map(|(i, b)| frame_of(b).map(|f| (i, f))).collect();
    let only: Vec<Frame> = frames.iter().map(|(_, f)| *f).collect();
    let desktop = texels_under(&only, DESKTOP_DEPTH_BYTES)?;
    let mobile = texels_under(&only, MOBILE_DEPTH_BYTES)?;
    let make = |texels: &[f32]| -> Vec<DepthField> { frames.iter().zip(texels).map(|((i, f), &t)| bake(&bodies[*i], f, t, *i, scenes, collision)).collect() };
    Ok((make(&desktop), make(&mobile)))
}

// ---------------------------------------------------------------------------------------------------------------
// Writing.

fn v3(v: V3) -> String {
    format!("{:.3} {:.3} {:.3}", v[0], v[1], v[2])
}

/// The stage's FluidBodies.tsv.
pub fn bodies_tsv(f: &StageFluids) -> String {
    let mut s = String::new();
    let _ = writeln!(s, "# FluidBodies.tsv for {} (cooked by nebula-import fluid_bodies.rs from the disc's placement tables).", f.stage);
    s.push_str(
        "# record body: kind, label, class, medium and its optics per unit (absorption and scattering r g b, the stage's water\n\
         # clear taken), waves (the share of the open sea's), where it is placed (zone, its StageObjInfo layer, the row's\n\
         # layer, object, l_id), its models and lower-detail models, origin and axes (side, up, front), size (Bowl, Sphere, AreaSphere: radius;\n\
         # AreaBox: half side, height from its base, half front; AreaCylinder: radius, height, radius; Ring and Road: the\n\
         # default width; mesh bodies: half extents), the physics bodies that hold it (indices; its own for a physics body),\n\
         # IceStep (1: Ice Mario's tiles can lie on it), triangles and area of its mesh, its rail (open or closed, then per\n\
         # point the point, its two controls, width and flow arguments), its fall (lip ends, drop, width, v0 in units/s,\n\
         # scroll du dv per step) and its depth field (fine width x height at a texel, coarse; desktop then mobile).\n\
         # record suppress: a Wii draw the native engine deletes or replaces (role) and the body that does (by).\n\
         # record emitter: an object of the fall and drip system (splash, mist, drops).\n",
    );
    s.push_str("record\tindex\tkind\tlabel\tclass\tmedium\tior\tsigma_a\tsigma_s\tg\twaves\tzone\tzone_layer\tlayer\tobject\tl_id\tmodel\tlods\tmaterial\torigin\tside\tup\tfront\tsize\tphysics\ticestep\ttriangles\tarea\trail\tfall\tdepth\n");
    for (i, b) in f.bodies.iter().enumerate() {
        let z = &f.zones[b.zone];
        let (sa, ss) = per_unit(b.medium, f.clarity);
        let rail = b.rail.as_ref().map_or("-".to_string(), |r| {
            let pts: Vec<String> = r.points.iter().map(|p| format!("{} {} {} {} {}", v3(p.points[0]), v3(p.points[1]), v3(p.points[2]), p.args[1], p.args[0])).collect();
            format!("{}:{}", if r.closed { "closed" } else { "open" }, pts.join(";"))
        });
        let fall = b.fall.as_ref().map_or("-".to_string(), |fd| {
            format!("{} {} {:.3} {:.3} {:.3} {:.6} {:.6}", v3(fd.lip[0]), v3(fd.lip[1]), fd.drop, fd.width, fd.v0, fd.scroll[0], fd.scroll[1])
        });
        let depth = {
            let d = f.depth_desktop.iter().find(|d| d.body == i);
            let m = f.depth_mobile.iter().find(|d| d.body == i);
            match (d, m) {
                (Some(d), Some(m)) => format!(
                    "{}x{}@{} {}x{}; {}x{}@{} {}x{}",
                    d.width, d.height, d.texel, d.coarse_width, d.coarse_height, m.width, m.height, m.texel, m.coarse_width, m.coarse_height
                ),
                _ => match b.kind {
                    BodyKind::Ring | BodyKind::Road => "analytic: the half-circle channel (OceanRing::calcWaterInfo)".into(),
                    BodyKind::Sphere | BodyKind::AreaSphere | BodyKind::Globe => "analytic: a ball, no bed".into(),
                    _ => "-".into(),
                },
            }
        };
        let physics = if b.physics.is_empty() { "-".to_string() } else { b.physics.iter().map(|p| p.to_string()).collect::<Vec<_>>().join(",") };
        let _ = writeln!(
            s,
            "body\t{i}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t-\t{}\t{}\t{}\t{}\t{}\t{physics}\t{}\t{}\t{:.1}\t{rail}\t{fall}\t{depth}",
            b.kind.name(),
            if b.label.is_empty() { "-" } else { &b.label },
            b.class.name(),
            b.medium.name,
            b.medium.ior,
            format!("{:.8} {:.8} {:.8}", sa[0], sa[1], sa[2]),
            format!("{:.8} {:.8} {:.8}", ss[0], ss[1], ss[2]),
            b.medium.g,
            b.waves,
            z.name,
            z.layer,
            b.layer,
            b.object,
            b.l_id,
            b.model,
            if b.lods.is_empty() { "-".to_string() } else { b.lods.join(",") },
            v3(b.origin),
            v3(b.axes[0]),
            v3(b.axes[1]),
            v3(b.axes[2]),
            v3(b.size),
            u8::from(b.icestep),
            b.triangles,
            b.area,
        );
    }
    for x in &f.suppressed {
        let z = &f.zones[x.zone];
        let _ = writeln!(
            s,
            "suppress\t-\t{}\t{}\t-\t-\t-\t-\t-\t-\t-\t{}\t{}\t{}\t{}\t{}\t{}\t-\t{}\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-",
            x.role.name(),
            x.by,
            z.name,
            z.layer,
            x.layer,
            x.object,
            x.l_id,
            x.model,
            x.material
        );
    }
    for e in &f.emitters {
        let z = &f.zones[e.zone];
        let _ = writeln!(s, "emitter\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t{}\t{}\t{}\t{}\t{}\t-\t-\t-\t{}\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-", z.name, z.layer, e.layer, e.object, e.l_id, v3(e.origin));
    }
    s
}

/// The stages fluid.tsv covers: rt_census_stages.txt's.
pub fn stage_names() -> Vec<&'static str> {
    STAGE_LIST.lines().filter(|l| !l.starts_with('#') && !l.trim().is_empty()).skip(1).filter_map(|l| l.split('\t').next()).collect()
}

/// The census of a whole disc: each stage's bodies by kind.
#[derive(Clone, Debug, Default)]
pub struct Census {
    pub stages: Vec<StageFluids>,
    /// Registry rows (line, model) a role needs placed and no placed object's archive holds.
    pub unreached: Vec<(usize, String)>,
    /// The archives the disc lacks that left a stage without its water (the stage is not in `stages`).
    pub lacking: BTreeSet<String>,
}

impl Census {
    pub fn stage(&self, name: &str) -> Option<&StageFluids> {
        self.stages.iter().find(|s| s.stage == name)
    }

    /// One line a stage: its body counts by kind, suppressed draws, emitters and depth bytes.
    pub fn table(&self) -> String {
        let mut s = String::from("stage\tbodies");
        for (k, n) in KINDS {
            let _ = write!(s, "\t{n}");
            let _ = k;
        }
        s.push_str("\tclasses\tsuppressed\temitters\tdepth_desktop\tdepth_mobile\n");
        for f in &self.stages {
            let _ = write!(s, "{}\t{}", f.stage, f.bodies.len());
            for (k, _) in KINDS {
                let _ = write!(s, "\t{}", f.count(k));
            }
            let classes: BTreeSet<&str> = f.bodies.iter().map(|b| b.class.name()).collect();
            let _ = writeln!(
                s,
                "\t{}\t{}\t{}\t{}\t{}",
                if classes.is_empty() { "-".to_string() } else { classes.into_iter().collect::<Vec<_>>().join(",") },
                f.suppressed.len(),
                f.emitters.len(),
                f.depth_desktop.iter().map(DepthField::bytes).sum::<usize>(),
                f.depth_mobile.iter().map(DepthField::bytes).sum::<usize>()
            );
        }
        s
    }
}

/// Cooks every stage from a source; refuses a stage the source lacks, a cook from an unplaced zone, an unplaced model
/// placed, a depth budget broken, and a registry row whose model no placed object reaches (a role other than
/// unplaced, actor and notfluid).
pub fn cook_all(source: &mut dyn FluidSource, registry: &Registry, stages: &[&str]) -> Result<Census> {
    cook_all_told(source, registry, stages, &mut |_, _| true)
}

/// `cook_all`, telling `tell(done, total)` the stages cooked before each stage and after the last; false from it stops
/// the cook ("the import was cancelled").
pub fn cook_all_told(
    source: &mut dyn FluidSource,
    registry: &Registry,
    stages: &[&str],
    tell: &mut dyn FnMut(usize, usize) -> bool,
) -> Result<Census> {
    let mut cooked = Vec::new();
    let census = cook_each_told(source, registry, stages, tell, &mut |stage| {
        cooked.push(stage);
        Ok(())
    })?;
    Ok(Census { stages: cooked, ..census })
}

/// `cook_all_told`, each stage's fluids to `take` as they are cooked: the census that comes back holds none.
pub fn cook_each_told(
    source: &mut dyn FluidSource,
    registry: &Registry,
    stages: &[&str],
    tell: &mut dyn FnMut(usize, usize) -> bool,
    take: &mut dyn FnMut(StageFluids) -> Result<()>,
) -> Result<Census> {
    let mut census = Census::default();
    let mut reached: BTreeSet<String> = BTreeSet::new();
    for (done, stage) in stages.iter().enumerate() {
        if !tell(done, stages.len()) {
            bail!("the import was cancelled");
        }
        let f = match cook_stage(source, registry, stage) {
            Ok(f) => f,
            // One stage of a disc that lacks one of its archives has no water; the rest of the game is made.
            Err(why) => match why.downcast_ref::<NotOnDisc>() {
                Some(gone) => {
                    census.lacking.insert(gone.path.clone());
                    continue;
                }
                None => return Err(why.context(format!("stage {stage}"))),
            },
        };
        verify_zones(source, &f)?;
        for (fields, cap) in [(&f.depth_desktop, DESKTOP_DEPTH_BYTES), (&f.depth_mobile, MOBILE_DEPTH_BYTES)] {
            let total: usize = fields.iter().map(DepthField::bytes).sum();
            if total > cap {
                bail!("{stage}: depth fields {total} bytes, past {cap}");
            }
        }
        reached.extend(f.reached.iter().cloned());
        take(f)?;
    }
    if !tell(stages.len(), stages.len()) {
        bail!("the import was cancelled");
    }
    for r in &registry.rows {
        if matches!(r.role, Role::Unplaced | Role::Actor | Role::NotFluid) {
            continue;
        }
        if !reached.iter().any(|m| pattern_matches(&r.model, m)) {
            census.unreached.push((r.line, r.model.clone()));
        }
    }
    for r in registry.rows.iter().filter(|r| r.role == Role::Unplaced) {
        if reached.iter().any(|m| pattern_matches(&r.model, m)) {
            bail!("fluid.tsv line {}: {} is listed unplaced, and a stage places it", r.line, r.model);
        }
    }
    Ok(census)
}

/// Cooks a disc (an image or an extraction): each stage's FluidBodies.tsv and its fluid paks (fluid_pack.rs, NFLD v1:
/// the bodies and the depth fields) Fluid.nfld (desktop) and FluidMobile.nfld under OUT/<stage>/, and OUT/census.tsv.
pub fn cook_disc(input: &Path, output: &Path) -> Result<Census> {
    let registry = Registry::shipped()?;
    let stages = stage_names();
    let mut partition = crate::Partition::open(input)?;
    let census = partition.read_files(|system, read| {
        let files = super::pak_files(system.fst())?;
        let mut source = DiscSource::new(&files, read);
        cook_all(&mut source, &registry, &stages)
    })?;
    std::fs::create_dir_all(output)?;
    for f in &census.stages {
        let dir = output.join(&f.stage);
        std::fs::create_dir_all(&dir)?;
        std::fs::write(dir.join("FluidBodies.tsv"), bodies_tsv(f))?;
        for (tier, file) in [(Tier::Desktop, "Fluid.nfld"), (Tier::Mobile, "FluidMobile.nfld")] {
            let bytes = fluid_pack::from_stage(f, tier).and_then(|p| fluid_pack::write(&p)).with_context(|| format!("{}: {file}", f.stage))?;
            std::fs::write(dir.join(file), bytes)?;
        }
    }
    std::fs::write(output.join("census.tsv"), census.table())?;
    Ok(census)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_shipped_registry_verifies() {
        Registry::shipped().unwrap();
    }

    /// A source no stage may be read from: the cook stopped before it.
    struct Unread;
    impl FluidSource for Unread {
        fn stage(&mut self, name: &str) -> Result<Option<Rc<StageTables>>> {
            panic!("{name} was read after the cook was stopped")
        }
        fn object(&mut self, name: &str, _: &Registry) -> Result<Option<Rc<ObjectData>>> {
            panic!("{name} was read after the cook was stopped")
        }
    }

    #[test]
    fn a_stopped_fluid_cook_reads_no_stage_and_says_so() {
        let registry = Registry::shipped().unwrap();
        let mut asked = Vec::new();
        let e = cook_all_told(&mut Unread, &registry, &["HoneyBeeKingdomGalaxy", "HeavenlyBeachGalaxy"], &mut |done, total| {
            asked.push((done, total));
            false
        })
        .unwrap_err();
        assert_eq!(format!("{e:#}"), "the import was cancelled");
        assert_eq!(asked, vec![(0, 2)]);
        // No stage: told its end once, and the census is empty.
        let mut asked = Vec::new();
        let census = cook_all_told(&mut Unread, &registry, &[], &mut |done, total| {
            asked.push((done, total));
            true
        })
        .unwrap();
        assert!(census.stages.is_empty());
        assert_eq!(asked, vec![(0, 0)]);
    }

    /// A disc with no stage archives but the named stage's own, which places the zone it lacks.
    struct Lacking;
    impl FluidSource for Lacking {
        fn stage(&mut self, name: &str) -> Result<Option<Rc<StageTables>>> {
            Ok((name == "HoneyBeeKingdomGalaxy").then(|| {
                let columns = vec![table::Column { hash: table::column_hash("name"), mask: u32::MAX, kind: Kind::Text, width: 32 }];
                let table = TableIr { columns, rows: vec![vec![Cell::Text(b"GoneZone".to_vec())]] };
                Rc::new(StageTables { tables: BTreeMap::from([("jmp/placement/common/stageobjinfo".to_string(), table)]) })
            }))
        }
        fn object(&mut self, name: &str, _: &Registry) -> Result<Option<Rc<ObjectData>>> {
            panic!("{name} was read for a stage that lacks a zone")
        }
    }

    #[test]
    fn a_stage_the_disc_lacks_files_of_has_no_water_and_is_named() {
        let registry = Registry::shipped().unwrap();
        let mut told = Vec::new();
        let census = cook_all_told(&mut Lacking, &registry, &["HoneyBeeKingdomGalaxy", "HeavenlyBeachGalaxy"], &mut |done, total| {
            told.push((done, total));
            true
        })
        .unwrap();
        assert!(census.stages.is_empty());
        let lacking: Vec<&str> = census.lacking.iter().map(String::as_str).collect();
        assert_eq!(lacking, ["StageData/GoneZone.arc", "StageData/HeavenlyBeachGalaxy.arc"]);
        assert_eq!(told, [(0, 2), (1, 2), (2, 2)], "a tick before each stage and after the last");
    }

    #[test]
    fn a_tr_matrix_is_the_games() {
        // makeMtxTR(0,0,0, 0,90,0): x goes to -z.
        let m = Mtx::tr_degrees([0.0; 3], [0.0, 90.0, 0.0]);
        let p = m.point([1.0, 0.0, 0.0]);
        assert!((p[0]).abs() < 1e-6 && (p[2] + 1.0).abs() < 1e-6, "{p:?}");
        // Z then Y then X: rotating (0, 90, 90) sends y to x.
        let m = Mtx::tr_degrees([10.0, 0.0, 0.0], [90.0, 0.0, 0.0]);
        let p = m.point([0.0, 1.0, 0.0]);
        assert!((p[0] - 10.0).abs() < 1e-5 && (p[2] - 1.0).abs() < 1e-5, "{p:?}");
    }

    #[test]
    fn a_collision_prism_gives_back_its_triangle() {
        let tri = kcl::Triangle { corners: [[0.0, 0.0, 0.0], [100.0, 0.0, 0.0], [0.0, 0.0, 100.0]], attribute: 0 };
        let bytes = kcl::from_triangles(&[tri]).unwrap();
        let ncol = kcl::Ncol::from_ncol(&bytes).unwrap();
        let t = collision_triangles(&ncol);
        assert_eq!(t.len(), 1);
        let mut corners: Vec<V3> = t[0].to_vec();
        corners.sort_by(|a, b| a.partial_cmp(b).unwrap());
        let want = [[0.0, 0.0, 0.0], [0.0, 0.0, 100.0], [100.0, 0.0, 0.0]];
        for (c, w) in corners.iter().zip(want) {
            assert!(length(sub(*c, w)) < 1e-3, "{corners:?}");
        }
    }

    #[test]
    fn a_stage_past_its_cap_takes_coarser_texels_and_fits() {
        let big = Frame { origin: [0.0; 3], u: [1.0, 0.0, 0.0], v: [0.0, 0.0, 1.0], up: [0.0, 1.0, 0.0], size: [100000.0, 100000.0], reach: 1.0, surface_mesh: false };
        let t = texels_under(&[big], DESKTOP_DEPTH_BYTES).unwrap();
        assert!(t[0] > DEPTH_TEXEL);
        assert!(field_bytes(&big, t[0]) <= DESKTOP_DEPTH_BYTES);
        assert!(field_bytes(&big, t[0] / 2.0) > DESKTOP_DEPTH_BYTES, "the smallest texel that fits");
        let small = Frame { size: [1000.0, 1000.0], ..big };
        assert_eq!(texels_under(&[small], MOBILE_DEPTH_BYTES).unwrap(), vec![DEPTH_TEXEL]);
    }
}
