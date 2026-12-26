//! Each stage's sun, moon and planets: one fixed record a stage, in the stage's own space (data/celestial.tsv), read
//! once as the stage loads. Nothing in it knows the camera, the player or an area. The light a surface gets, the disc
//! the eye sees, the flare and the shadow read the same direction, and that direction is held to the body the sky model
//! paints (C-14). The renderer's side is runtime/include/galaxy/render/pbr/celestial.h: the same bytes, in the pak's
//! NPBR section (pbr_pack.rs).

use super::debake::{cross, dot, luma, unit, V3};
use super::debake_map::{Art, At, Laid};
use super::materials_table::{Table, TableError};
use super::art_split;
use std::collections::{BTreeMap, BTreeSet};

/// What a body is. The numbers are the record's.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Kind {
    Sun = 0,
    /// A lit planet that fills part of the sky: a wide soft light.
    PlanetShine = 1,
    LavaSun = 2,
    GalaxyCore = 3,
    Moon = 4,
    /// A sun the sky's picture does not show and the renderer draws: the player can look up and find it.
    AuthoredSkySun = 5,
}

const KINDS: [(&str, Kind); 6] = [
    ("sun", Kind::Sun),
    ("planet-shine", Kind::PlanetShine),
    ("lava-sun", Kind::LavaSun),
    ("galaxy-core", Kind::GalaxyCore),
    ("moon", Kind::Moon),
    ("sky-sun", Kind::AuthoredSkySun),
];

impl Kind {
    /// A disc of its own in the sky that lights with a hard edge: a stage has one at most. The others fill a part of the
    /// sky and light softly.
    pub fn is_sun(self) -> bool {
        matches!(self, Kind::Sun | Kind::Moon | Kind::AuthoredSkySun)
    }
}

/// Where a body stands.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Toward {
    /// A unit vector of the stage.
    At(V3),
    /// The middle of the painted body's own mesh, turned with the sky: the cook reads it.
    Mesh,
    /// The brightest part of the stage's own sky, its painted bodies left out, turned with the sky: the cook finds it in
    /// the cube it draws (sky_hdr.rs `Sky::brightest_open`). For a sun the sky's art paints as a glow and not as a mesh
    /// of its own: where the player looks up and sees the light come from.
    Sky,
    /// The light-weighted mean way of the stage's own sky over its horizon, its painted bodies left out, turned with the
    /// sky (sky_hdr.rs `Sky::mean_way_open`): for a sky that paints no glow (a sea of clouds lit from above, an aurora),
    /// where most of the light it gives comes from.
    SkyMean,
}

/// A body painted in a sky model.
#[derive(Clone, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub struct Painted {
    pub model: String,
    pub material: String,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Body {
    pub kind: Kind,
    pub toward: Toward,
    /// Degrees from its middle to its rim.
    pub radius: f64,
    /// Lux on a face square to it, linear Rec.709: 314 lights a white wall to 100 cd/m2.
    pub light: V3,
    pub painted: Option<Painted>,
    pub line: usize,
}

/// A window of a room: light from outside through one place.
#[derive(Clone, Debug, PartialEq)]
pub struct Portal {
    pub toward: V3,
    pub radius: f64,
    pub light: V3,
}

/// A scripted change of the stage's light, the only kind there is: `celestial_set_phase(id, seconds)`.
#[derive(Clone, Debug, PartialEq)]
pub struct Phase {
    pub id: u32,
    /// What the bodies' light, and the sky's, are times.
    pub light: V3,
    pub sky: f64,
    pub exposure: [f64; 2],
}

#[derive(Clone, Debug, PartialEq)]
pub struct Stage {
    pub name: String,
    /// The sky's models, the outermost first; empty: none.
    pub sky: Vec<String>,
    /// The sky's turn in degrees about x, then y, then z, its painted bodies with it.
    pub turn: V3,
    /// cd/m2 a unit of the sky's art.
    pub scale: f64,
    /// The lighting sky's least mean, cd/m2: the light every ray leaving the scene meets; 0: the drawn sky as it is.
    pub lighting: f64,
    /// The least and the most luminance the eye settles to as white, cd/m2.
    pub exposure: [f64; 2],
    /// No body and no sky light comes in but through its portals.
    pub interior: bool,
    pub bodies: Vec<Body>,
    pub portals: Vec<Portal>,
    pub phases: Vec<Phase>,
    pub line: usize,
}

pub const BODIES_MOST: usize = 4;
pub const PORTALS_MOST: usize = 8;
pub const PHASES_MOST: usize = 4;

const FILE: &str = "celestial.tsv";

/// The sky's turn as rows: a point of the sky model times it is where the stage has it.
pub fn turn_rows(degrees: V3) -> [V3; 3] {
    let [(sx, cx), (sy, cy), (sz, cz)] = degrees.map(|d| d.to_radians().sin_cos());
    // Rz Ry Rx, as the game turns a placed model.
    [[cy * cz, sx * sy * cz - cx * sz, cx * sy * cz + sx * sz], [cy * sz, sx * sy * sz + cx * cz, cx * sy * sz - sx * cz], [-sy, sx * cy, cx * cy]]
}

pub fn turned(rows: &[V3; 3], v: V3) -> V3 {
    rows.map(|r| dot(r, v))
}

fn degrees_between(a: V3, b: V3) -> f64 {
    // By the chord and not the cosine, which has no digits left near 1.
    let (a, b) = (unit(a), unit(b));
    let c = [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
    (2.0 * (0.5 * dot(c, c).sqrt()).min(1.0).asin()).to_degrees()
}

/// Reads the table: a `stage` or `interior` row opens a stage, the rows after it with its name are its bodies, portals
/// and phases.
pub fn parse(text: &str) -> Result<Vec<Stage>, TableError> {
    // "lighting" may be left out: a table without it lights every sky as drawn.
    let head = text.lines().find(|l| !l.is_empty() && !l.starts_with('#')).unwrap_or("");
    let mut columns = vec!["stage", "row", "toward", "radius", "light", "of", "turn", "exposure", "sky", "note"];
    if head.trim_end_matches('\r').split('\t').any(|c| c == "lighting") {
        columns.push("lighting");
    }
    let table = Table::read(FILE, text, &columns)?;
    let mut out: Vec<Stage> = Vec::new();
    let mut seen = BTreeSet::new();
    for c in table.rows() {
        let wide = |v: [f32; 3]| v.map(f64::from);
        let (name, row) = (c.text("stage").to_string(), c.text("row"));
        let exposure = c.numbers::<2>("exposure")?.map(|e| e.map(f64::from));
        if let Some(e) = exposure.filter(|e| !(1.0 <= e[0] && e[0] <= e[1] && e[1] <= 10000.0)) {
            return Err(c.fault(format!("exposure {e:?} is not a range of cd/m2")));
        }
        if matches!(row, "stage" | "interior") {
            if name.is_empty() || name.len() >= 32 || !seen.insert(name.clone()) {
                return Err(c.fault(format!("stage {name:?} has no name of its own")));
            }
            out.push(Stage {
                name,
                sky: c.text("of").split_ascii_whitespace().map(str::to_string).collect(),
                turn: c.numbers::<3>("turn")?.map_or([0.0; 3], wide),
                scale: f64::from(c.number("sky", 100.0, 0.0, 10000.0)?),
                lighting: f64::from(c.number("lighting", 0.0, 0.0, 10000.0)?),
                exposure: exposure.ok_or_else(|| c.fault("a stage needs its exposure"))?,
                interior: row == "interior",
                bodies: Vec::new(),
                portals: Vec::new(),
                phases: Vec::new(),
                line: c.line,
            });
            continue;
        }
        let Some(stage) = out.last_mut().filter(|s| s.name == name) else {
            return Err(c.fault(format!("a row of {name:?} before its stage row")));
        };
        let light = c.numbers::<3>("light")?.map(wide).filter(|l| l.iter().all(|v| *v >= 0.0)).ok_or_else(|| c.fault("no light"))?;
        if row == "phase" {
            let id: u32 = c.text("of").parse().ok().filter(|i| *i > 0).ok_or_else(|| c.fault("a phase's number, from 1, goes under `of`"))?;
            if stage.phases.iter().any(|p| p.id == id) || stage.phases.len() == PHASES_MOST {
                return Err(c.fault("the phase is there already, or there are four"));
            }
            let exposure = exposure.unwrap_or(stage.exposure);
            stage.phases.push(Phase { id, light, sky: f64::from(c.number("sky", 1.0, 0.0, 100.0)?), exposure });
            continue;
        }
        let radius = f64::from(c.number("radius", 0.0, 0.0, 89.0)?);
        if radius <= 0.0 {
            return Err(c.fault("a light needs its size: a point has no penumbra"));
        }
        let toward = match c.text("toward") {
            "mesh" => Toward::Mesh,
            "sky" => Toward::Sky,
            "sky-mean" => Toward::SkyMean,
            _ => {
                let v = c.numbers::<3>("toward")?.map(wide).ok_or_else(|| c.fault("toward what?"))?;
                let long = dot(v, v).sqrt();
                if (long - 1.0).abs() > 0.002 {
                    return Err(c.fault(format!("toward {v:?} is {long:.4} long, not 1")));
                }
                Toward::At(unit(v))
            }
        };
        if row == "portal" {
            let Toward::At(toward) = toward else { return Err(c.fault("a portal's place is given in numbers")) };
            if !stage.interior || stage.portals.len() == PORTALS_MOST {
                return Err(c.fault("a portal is a room's, and a room has eight at most"));
            }
            stage.portals.push(Portal { toward, radius, light });
            continue;
        }
        let kind = KINDS.iter().find(|k| k.0 == row).map(|k| k.1).ok_or_else(|| c.fault(format!("unknown row {row:?}")))?;
        let painted = match c.text("of") {
            "" => None,
            of => {
                let (model, material) = of.split_once('/').ok_or_else(|| c.fault("the painted body is model/material"))?;
                if !stage.sky.iter().any(|s| s == model) {
                    return Err(c.fault(format!("{model:?} is not one of the stage's skies")));
                }
                Some(Painted { model: model.to_string(), material: material.to_string() })
            }
        };
        if stage.interior {
            return Err(c.fault("no body lights a room: give it portals"));
        }
        if stage.bodies.len() == BODIES_MOST {
            return Err(c.fault("a stage has four bodies at most"));
        }
        if toward == Toward::Mesh && painted.is_none() {
            return Err(c.fault("no painted body to take the place from"));
        }
        if matches!(toward, Toward::Sky | Toward::SkyMean) && (stage.sky.is_empty() || painted.is_some() || !kind.is_sun()) {
            return Err(c.fault("a place in the sky is a sun's, of a stage with a sky, and painted by no mesh of its own"));
        }
        stage.bodies.push(Body { kind, toward, radius, light, painted, line: c.line });
    }
    Ok(out)
}

pub fn shipped() -> Result<Vec<Stage>, TableError> {
    parse(include_str!("../../data/celestial.tsv"))
}

/// A painted body as its sky model has it, seen from the model's middle.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Seen {
    /// The middle of its light, a unit vector of the sky model.
    pub toward: V3,
    /// The half angle of the round cap with its solid angle, degrees.
    pub radius: f64,
    /// Its mean light over that solid angle, linear, 1 at the art's white.
    pub mean: V3,
    /// Which material of the model it is.
    pub material: usize,
}

const SEEN_POINTS: usize = 16384;

/// A material of a sky model seen from the middle: where it shines from, and how wide it is. None: nothing of it is
/// there to see.
pub fn seen(laid: &Laid, material: usize) -> Option<Seen> {
    let m = laid.ir.materials.get(material)?;
    let split = art_split::split(m).ok()?;
    let art = Art { laid, m, split: &split };
    let (points, area) = art.points(material, SEEN_POINTS);
    let each = area / points.len().max(1) as f64;
    let (mut toward, mut solid, mut mean) = ([0.0; 3], 0.0, [0.0; 3]);
    for (shape, at) in &points {
        let At { corner, share } = *at;
        let posed = &laid.posed[*shape];
        let place = |v: usize| posed.positions[v];
        let p = [0, 1, 2].map(|k: usize| (0..3).map(|c| share[c] * place(corner[c])[k]).sum::<f64>());
        let side = |c: usize| [0, 1, 2].map(|k: usize| place(corner[c])[k] - place(corner[0])[k]);
        let far = dot(p, p);
        if far <= 0.0 {
            continue;
        }
        // The solid angle a piece of the mesh covers.
        let face = unit(cross(side(1), side(2)));
        let angle = each * dot(face, p).abs() / (far * far.sqrt());
        let [r, g, b, a] = art.show(*shape, at, false);
        let light = [r, g, b].map(|v| super::debake::srgb_to_linear(v.clamp(0.0, 1.0)) * a);
        solid += angle;
        let d = unit(p);
        for k in 0..3 {
            mean[k] += light[k] * angle;
            toward[k] += d[k] * luma(light) * angle;
        }
    }
    if solid <= 0.0 || dot(toward, toward) <= 0.0 {
        return None;
    }
    let cap = (1.0 - (solid / std::f64::consts::TAU).min(1.0)).acos().to_degrees();
    Some(Seen { toward: unit(toward), radius: cap, mean: mean.map(|v| v / solid), material })
}

/// The painted bodies of the skies, by model and material.
pub type SkyBodies = BTreeMap<Painted, Seen>;

/// The most a body's light may point past the disc the sky paints for it, degrees.
pub const DISC_MOST: f64 = 0.5;

/// A body's place in its stage: the record's, or the painted mesh's turned with the sky; and how far off the painted
/// disc it is (0 where the renderer draws the body itself).
pub fn place_of(stage: &Stage, body: &Body, skies: &SkyBodies) -> Result<(V3, f64, u32), String> {
    let Some(painted) = &body.painted else {
        return match body.toward {
            Toward::At(toward) => Ok((toward, 0.0, u32::MAX)),
            Toward::Sky | Toward::SkyMean => Err(format!("{}: its {:?} stands where its sky's light is, which no cooked sky gave", stage.name, body.kind)),
            Toward::Mesh => Err(format!("{}: a body of no mesh and no place", stage.name)),
        };
    };
    let seen = skies.get(painted).ok_or_else(|| format!("{}: {}/{} is not in the sky's model", stage.name, painted.model, painted.material))?;
    let disc = turned(&turn_rows(stage.turn), seen.toward);
    let toward = match body.toward {
        Toward::At(v) => v,
        Toward::Mesh | Toward::Sky | Toward::SkyMean => disc,
    };
    Ok((toward, degrees_between(toward, disc), seen.material as u32))
}

/// The least a sky's brightest part stands over the ring of sky at its height for a sun to be placed on it (sky_hdr.rs
/// `Sky::brightest_open`): under it the sky shows no glow of its own to place a sun by, and the table gives the place in
/// numbers or by the sky's mean instead. On the disc Gusty Garden's sun glow stands 2.0 times over its ring and
/// Honeyhive's haze along its horizon 1.5 times.
pub const SKY_SUN_LEAST: f64 = 1.75;

/// The least height a sun placed on its sky stands at over the stage's horizon (its y): sin 5 degrees. A cloud sky's
/// brightest part lies under its horizon, in the clouds the stage stands over, and lit nothing from there.
pub const SKY_SUN_RISE_LEAST: f64 = 0.0871557;

impl Toward {
    /// A place the cook finds in the stage's sky.
    pub fn in_the_sky(self) -> bool {
        matches!(self, Toward::Sky | Toward::SkyMean)
    }
}

impl Stage {
    /// The stage with its suns placed where its sky's light is (`Toward::Sky`, `Toward::SkyMean`): `find` gives, for
    /// either, the way in the sky model's own space and its measure (sky_hdr.rs `Sky::brightest_open`: how many times
    /// the sky about it the brightest part is; `Sky::mean_way_open`: how far the mean leans, 0 to 1), None where the stage
    /// has no sky or the sky gives none.
    pub fn placed(&self, find: &dyn Fn(Toward) -> Option<(V3, f64)>) -> Result<Stage, String> {
        let mut out = self.clone();
        for b in out.bodies.iter_mut().filter(|b| b.toward.in_the_sky()) {
            let Some((toward, measure)) = find(b.toward) else {
                return Err(format!("{}: its {:?} stands where its sky's light is, and it has no sky that gives one", self.name, b.kind));
            };
            if dot(toward, toward) < 0.5 || !measure.is_finite() {
                return Err(format!("{}: its sky gives no way to place its {:?} by", self.name, b.kind));
            }
            if b.toward == Toward::Sky && measure < SKY_SUN_LEAST {
                return Err(format!(
                    "{}: its sky's brightest part stands {measure:.2} times over the sky about it, under {SKY_SUN_LEAST}: no light of its own to place a sun by; give it in numbers or by its sky's mean",
                    self.name
                ));
            }
            b.toward = Toward::At(unit(turned(&turn_rows(self.turn), toward)));
        }
        Ok(out)
    }
}

/// What is wrong with the stages' records against the game's own stages and skies (C-14): a stage with none, a record
/// of no stage, a second sun, a body off its painted disc.
pub fn faults(stages: &[Stage], game: &BTreeSet<String>, skies: &SkyBodies) -> Vec<String> {
    let have: BTreeSet<&str> = stages.iter().map(|s| s.name.as_str()).collect();
    let mut out: Vec<String> = game.iter().filter(|g| !have.contains(g.as_str())).map(|g| format!("{g}: no celestial record")).collect();
    out.extend(stages.iter().filter(|s| !game.contains(&s.name)).map(|s| format!("{}: the game has no such stage", s.name)));
    for s in stages {
        if s.bodies.is_empty() && !s.interior {
            out.push(format!("{}: nothing lights it, and it is no room", s.name));
        }
        let suns = s.bodies.iter().filter(|b| b.kind.is_sun()).count();
        if suns > 1 {
            out.push(format!("{}: {suns} suns, and a stage has one", s.name));
        }
        for b in s.bodies.iter().filter(|b| !b.toward.in_the_sky()) {
            match place_of(s, b, skies) {
                Ok((_, off, _)) if off > DISC_MOST => out.push(format!("{}: its {:?} points {off:.2} degrees off the disc the sky paints", s.name, b.kind)),
                Ok(_) => {}
                Err(e) => out.push(e),
            }
        }
    }
    out
}

/// A stage's `Celestial`, word for word celestial.h's. `sky`: its sky's number among the cooked ones.
pub fn record(s: &Stage, sky: Option<u32>, skies: &SkyBodies) -> Result<[u8; STAGE_BYTES], String> {
    let mut out = Vec::with_capacity(STAGE_BYTES);
    let f = |out: &mut Vec<u8>, v: f64| out.extend((v as f32).to_le_bytes());
    let w = |out: &mut Vec<u8>, v: u32| out.extend(v.to_le_bytes());
    for k in 0..BODIES_MOST {
        match s.bodies.get(k) {
            Some(b) => {
                let (toward, _, material) = place_of(s, b, skies)?;
                toward.iter().for_each(|v| f(&mut out, *v));
                f(&mut out, b.radius.to_radians());
                b.light.iter().for_each(|v| f(&mut out, *v));
                w(&mut out, b.kind as u32);
                w(&mut out, material);
                (0..3).for_each(|_| w(&mut out, 0));
            }
            None => out.extend([0u8; 48]),
        }
    }
    for k in 0..PORTALS_MOST {
        match s.portals.get(k) {
            Some(p) => {
                p.toward.iter().for_each(|v| f(&mut out, *v));
                f(&mut out, p.radius.to_radians());
                p.light.iter().for_each(|v| f(&mut out, *v));
                w(&mut out, 0);
            }
            None => out.extend([0u8; 32]),
        }
    }
    for k in 0..PHASES_MOST {
        match s.phases.get(k) {
            Some(p) => {
                p.light.iter().for_each(|v| f(&mut out, *v));
                f(&mut out, p.sky);
                p.exposure.iter().for_each(|v| f(&mut out, *v));
                w(&mut out, p.id);
                w(&mut out, 0);
            }
            None => out.extend([0u8; 32]),
        }
    }
    for row in turn_rows(s.turn) {
        row.iter().for_each(|v| f(&mut out, *v));
        f(&mut out, 0.0);
    }
    f(&mut out, s.scale);
    s.exposure.iter().for_each(|v| f(&mut out, *v));
    w(&mut out, sky.unwrap_or(u32::MAX));
    for v in [s.bodies.len(), s.portals.len(), s.phases.len(), usize::from(s.interior)] {
        w(&mut out, v as u32);
    }
    out.try_into().map_err(|_| format!("{}: its record is of another length", s.name))
}

/// What is wrong with a record read back from a pak of `skies` skies (celestial.cpp `fault`, rule for rule).
pub fn check(record: &[u8; STAGE_BYTES], skies: u32) -> Result<(), &'static str> {
    let w = |at: usize| u32::from_le_bytes(record[at..at + 4].try_into().expect("four bytes"));
    let f = |at: usize| f32::from_bits(w(at));
    let f3 = |at: usize| [f(at), f(at + 4), f(at + 8)];
    let unit = |v: [f32; 3]| (v.iter().map(|v| v * v).sum::<f32>() - 1.0).abs() < 1e-3;
    let light = |v: [f32; 3]| v.iter().all(|v| v.is_finite() && *v >= 0.0);
    let size = |v: f32| v > 0.0 && v < std::f32::consts::FRAC_PI_2;
    let eye = |low: f32, high: f32| high.is_finite() && low > 0.0 && low <= high;
    let (bodies, portals, phases, interior) = (w(COUNTS), w(COUNTS + 4), w(COUNTS + 8), w(COUNTS + 12) & 1 != 0);
    if bodies as usize > BODIES_MOST || portals as usize > PORTALS_MOST || phases as usize > PHASES_MOST {
        return Err("more bodies, portals or phases than a record holds");
    }
    for k in 0..bodies as usize {
        let at = k * 48;
        if !unit(f3(at)) || !size(f(at + 12)) || !light(f3(at + 16)) {
            return Err("a body with no direction, size or light");
        }
        if w(at + 28) > Kind::AuthoredSkySun as u32 {
            return Err("a body of an unknown kind");
        }
    }
    if (0..bodies as usize).filter(|k| is_sun(w(k * 48 + 28))).count() > 1 {
        return Err("more than one sun");
    }
    for k in 0..portals as usize {
        let at = BODIES_MOST * 48 + k * 32;
        if !unit(f3(at)) || !size(f(at + 12)) || !light(f3(at + 16)) {
            return Err("a portal with no direction, size or light");
        }
    }
    for k in 0..phases as usize {
        let at = BODIES_MOST * 48 + PORTALS_MOST * 32 + k * 32;
        if w(at + 24) == 0 || !light(f3(at)) || !(f(at + 12).is_finite() && f(at + 12) >= 0.0) || !eye(f(at + 16), f(at + 20)) {
            return Err("a phase with no number, light or exposure");
        }
    }
    if !eye(f(COUNTS - 12), f(COUNTS - 8)) || !(f(COUNTS - 16).is_finite() && f(COUNTS - 16) >= 0.0) {
        return Err("no exposure");
    }
    if w(COUNTS - 4) != u32::MAX && w(COUNTS - 4) >= skies {
        return Err("a sky the pak does not hold");
    }
    if interior != (bodies == 0) {
        return Err("a room with a sun, or a stage with none");
    }
    if !(0..3).all(|k| unit(f3(COUNTS - 64 + k * 16))) {
        return Err("a sky that is not turned but bent");
    }
    Ok(())
}

/// Where a record's counts stand, after its exposure.
const COUNTS: usize = STAGE_BYTES - 16;

fn is_sun(kind: u32) -> bool {
    KINDS.iter().any(|k| k.1 as u32 == kind && k.1.is_sun())
}

/// Which body of a record is the stage's one sun; u32::MAX: none has a disc.
pub fn sun_of(record: &[u8; STAGE_BYTES]) -> u32 {
    let w = |at: usize| u32::from_le_bytes(record[at..at + 4].try_into().expect("four bytes"));
    (0..w(COUNTS).min(BODIES_MOST as u32)).find(|&k| is_sun(w(k as usize * 48 + 28))).unwrap_or(u32::MAX)
}

/// The body a record's stage is lit by from outside (celestial.cpp `key_of`, rule for rule): its sun, else the brightest
/// of its wide bodies (a lit planet, a lava sun, a galaxy's core) by the luminance of its light, the first of two alike;
/// with its way in the stage and its kind. None: a room.
pub fn key_of(record: &[u8; STAGE_BYTES]) -> Option<(u32, [f32; 3], Kind)> {
    let w = |at: usize| u32::from_le_bytes(record[at..at + 4].try_into().expect("four bytes"));
    let f = |at: usize| f32::from_bits(w(at));
    let count = w(COUNTS).min(BODIES_MOST as u32);
    let wide = |kind: u32| [Kind::PlanetShine, Kind::LavaSun, Kind::GalaxyCore].iter().any(|k| *k as u32 == kind);
    let key = match sun_of(record) {
        u32::MAX => {
            let mut found = None;
            let mut most = 0.0f32;
            for k in (0..count).filter(|&k| wide(w(k as usize * 48 + 28))) {
                let at = k as usize * 48 + 16;
                let light = 0.2126 * f(at) + 0.7152 * f(at + 4) + 0.0722 * f(at + 8);
                if light.is_finite() && light > most {
                    most = light;
                    found = Some(k);
                }
            }
            found?
        }
        sun => sun,
    };
    let at = key as usize * 48;
    let kind = KINDS.iter().map(|k| k.1).find(|k| *k as u32 == w(at + 28))?;
    Some((key, [f(at), f(at + 4), f(at + 8)], kind))
}

/// The bytes of a stage's `Celestial`.
pub const STAGE_BYTES: usize = BODIES_MOST * 48 + PORTALS_MOST * 32 + PHASES_MOST * 32 + 48 + 16 + 16;

#[cfg(test)]
mod tests {
    use super::*;

    const HEAD: &str = "stage\trow\ttoward\tradius\tlight\tof\tturn\texposure\tsky\tlighting\tnote\n";

    fn read(rows: &str) -> Result<Vec<Stage>, TableError> {
        parse(&format!("{HEAD}{rows}"))
    }

    fn sky(toward: V3) -> SkyBodies {
        BTreeMap::from([(
            Painted { model: "orbit".into(), material: "Sun".into() },
            Seen { toward: unit(toward), radius: 9.0, mean: [0.1; 3], material: 3 },
        )])
    }

    #[test]
    fn the_sky_turns_and_its_sun_with_it() {
        // The orbit sky's sun on the horizon, turned 30 degrees about x, then the stage's own bearing.
        let sun = [0.003, -0.012, -1.0];
        let up = turned(&turn_rows([30.0, 0.0, 0.0]), sun);
        assert!((0..3).all(|k| (up[k] - [0.003, 0.490, -0.872][k]).abs() < 0.001), "{up:?}");
        let egg = turned(&turn_rows([30.0, 43.312305, 0.0]), sun);
        assert!((0..3).all(|k| (egg[k] - [-0.596, 0.490, -0.636][k]).abs() < 0.001), "{egg:?}");
        let blast = turned(&turn_rows([30.0, 45.0, 0.0]), sun);
        assert!((0..3).all(|k| (blast[k] - [-0.614, 0.490, -0.619][k]).abs() < 0.001), "{blast:?}");
    }

    #[test]
    fn a_stage_with_no_record_or_a_sun_off_its_disc_is_refused() {
        let game = BTreeSet::from(["One".to_string()]);
        let good = read("One\tstage\t\t\t\torbit\t30 0 0\t60 120\nOne\tsun\t0.0 0.5 -0.8660\t1\t314 300 280\torbit/Sun\n").unwrap();
        assert_eq!(faults(&good, &game, &sky([0.0, 0.0, -1.0])), Vec::<String>::new());
        assert_eq!(record(&good[0], Some(0), &sky([0.0, 0.0, -1.0])).unwrap().len(), STAGE_BYTES);
        // A disc a degree away.
        let off = faults(&good, &game, &sky([0.0, 0.0175, -1.0])).join("; ");
        assert!(off.contains("off the disc"), "{off}");
        let two = BTreeSet::from(["One".to_string(), "Two".to_string()]);
        assert!(faults(&good, &two, &sky([0.0, 0.0, -1.0])).join("; ").contains("Two: no celestial record"));
        assert!(faults(&good, &BTreeSet::new(), &sky([0.0, 0.0, -1.0])).join("; ").contains("no such stage"));
        // A second sun, as an area's own light would make it.
        let mut twice = good.clone();
        twice[0].bodies.push(Body { kind: Kind::AuthoredSkySun, toward: Toward::At([0.0, 1.0, 0.0]), painted: None, ..good[0].bodies[0].clone() });
        assert!(faults(&twice, &game, &sky([0.0, 0.0, -1.0])).join("; ").contains("2 suns"));
        twice[0].bodies[1].kind = Kind::PlanetShine;
        assert!(faults(&twice, &game, &sky([0.0, 0.0, -1.0])).is_empty(), "a planet's shine beside the sun is no second sun");
        let mesh = read("One\tstage\t\t\t\torbit\t30 0 0\t60 120\nOne\tsun\tmesh\t1\t314 300 280\torbit/Sun\n").unwrap();
        let (toward, off, material) = place_of(&mesh[0], &mesh[0].bodies[0], &sky([0.0, 0.0, -1.0])).unwrap();
        assert!((toward[1] - 0.5).abs() < 1e-9 && off == 0.0 && material == 3);
    }

    #[test]
    fn a_sun_in_the_sky_stands_where_the_sky_glows_turned_with_it() {
        let rows = "One\tstage\t\t\t\torbit\t0 90 0\t60 120\nOne\tsky-sun\tsky\t1\t314 300 280\nOne\tplanet-shine\t0 -1 0\t60\t20 20 30\n";
        let stages = read(rows).unwrap();
        let game = BTreeSet::from(["One".to_string()]);
        assert_eq!(faults(&stages, &game, &SkyBodies::new()), Vec::<String>::new(), "a place the cook finds is no fault before it");
        assert!(record(&stages[0], Some(0), &SkyBodies::new()).unwrap_err().contains("which no cooked sky gave"), "no record before the cook places it");
        // The sky's glow on its model's +z; the sky turned 90 degrees about y puts it on the stage's +x.
        let glow = |_: Toward| Some(([0.0, 0.0, 1.0], 12.0));
        let placed = stages[0].placed(&glow).unwrap();
        let Toward::At(way) = placed.bodies[0].toward else { panic!("not placed") };
        assert!((way[0] - 1.0).abs() < 1e-9 && way[1].abs() < 1e-9 && way[2].abs() < 1e-9, "{way:?}");
        assert_eq!(placed.bodies[1], stages[0].bodies[1], "the planet stays where the table has it");
        assert_eq!(record(&placed, Some(0), &SkyBodies::new()).unwrap().len(), STAGE_BYTES);
        // A sky that shows no light of its own, or none at all, places nothing.
        assert!(stages[0].placed(&|_| Some(([0.0, 0.0, 1.0], 1.4))).unwrap_err().contains("give it in numbers"));
        assert!(stages[0].placed(&|_| None).unwrap_err().contains("no sky"));
        assert!(stages[0].placed(&|_| Some(([0.0, 0.0, 1.0], f64::NAN))).is_err(), "planted: a measure that is no number");
        // By the sky's mean, however little it leans: a sea of clouds lights from above.
        let mean = read(&rows.replace("sky-sun\tsky\t", "sky-sun\tsky-mean\t")).unwrap();
        assert_eq!(mean[0].bodies[0].toward, Toward::SkyMean);
        let asked = std::cell::Cell::new(None);
        let up = mean[0].placed(&|t| {
            asked.set(Some(t));
            Some(([0.0, 1.0, 0.0], 0.5))
        });
        let Toward::At(way) = up.unwrap().bodies[0].toward else { panic!("not placed") };
        assert!(asked.get() == Some(Toward::SkyMean) && (way[1] - 1.0).abs() < 1e-9, "{way:?}");
        // Only a sun's place is the sky's, of a stage with a sky and no mesh of its own.
        let bare = "One\tstage\t\t\t\t\t\t60 120\n";
        assert!(read(&format!("{bare}One\tsky-sun\tsky\t1\t1 1 1\n")).unwrap_err().what.contains("place in the sky"));
        let orbit = "One\tstage\t\t\t\torbit\t\t60 120\n";
        assert!(read(&format!("{orbit}One\tplanet-shine\tsky\t60\t1 1 1\n")).unwrap_err().what.contains("place in the sky"));
        assert!(read(&format!("{orbit}One\tsun\tsky\t1\t1 1 1\torbit/Sun\n")).unwrap_err().what.contains("place in the sky"));
    }

    #[test]
    fn a_stage_without_a_sun_is_lit_by_its_brightest_wide_body() {
        let molten = read("Hell\tstage\t\t\t\t\t\t70 160\nHell\tlava-sun\t0 1 0\t72.5\t262 82.6 162\nHell\tlava-sun\t0 -1 0\t89\t303 47.7 1.13\n").unwrap();
        let record = record(&molten[0], None, &SkyBodies::new()).unwrap();
        assert_eq!(sun_of(&record), u32::MAX, "no disc");
        let (body, way, kind) = key_of(&record).unwrap();
        assert!(body == 0 && way == [0.0, 1.0, 0.0] && kind == Kind::LavaSun, "the brighter, overhead");
        let lower = read("Hell\tstage\t\t\t\t\t\t70 160\nHell\tlava-sun\t0 1 0\t72.5\t26 8 16\nHell\tlava-sun\t0 -1 0\t89\t303 47.7 1.13\n").unwrap();
        assert_eq!(key_of(&super::record(&lower[0], None, &SkyBodies::new()).unwrap()).unwrap().0, 1, "planted: the lower one brighter");
        let lit = read("Sky\tstage\t\t\t\t\t\t70 160\nSky\tplanet-shine\t0 -1 0\t60\t900 900 900\nSky\tmoon\t0 1 0\t1\t1 1 1\n").unwrap();
        assert_eq!(key_of(&super::record(&lit[0], None, &SkyBodies::new()).unwrap()).unwrap().2, Kind::Moon, "a sun, however dim, is the key");
        let room = read("Room\tinterior\t\t\t\t\t\t60 120\nRoom\tportal\t1 0 0\t20\t90 100 120\n").unwrap();
        assert!(key_of(&super::record(&room[0], None, &SkyBodies::new()).unwrap()).is_none(), "a room has none");
    }

    #[test]
    fn the_shipped_table_places_no_sun_on_the_planet_light() {
        // The game's planet light stands at 700000 700000 700000 for every stage: no sun is put there by a guess.
        let even = 1.0 / 3.0f64.sqrt();
        for s in shipped().unwrap() {
            for b in &s.bodies {
                if let Toward::At(v) = b.toward {
                    assert!(!(0..3).all(|k| (v[k] - even).abs() < 0.001), "{}: its {:?} stands on the planet light", s.name, b.kind);
                }
            }
            // Every stage but a room is lit from outside, and has one key: a sun, else a wide body.
            assert!(s.interior || s.bodies.iter().any(|b| b.kind.is_sun() || matches!(b.kind, Kind::PlanetShine | Kind::LavaSun | Kind::GalaxyCore)), "{}", s.name);
        }
    }

    #[test]
    fn a_faulty_row_is_refused() {
        let stage = "One\tstage\t\t\t\torbit\t\t60 120\n";
        assert!(read("One\tsun\t0 1 0\t1\t1 1 1\n").is_err());
        assert!(read(&format!("{stage}One\tsun\t0 1 1\t1\t1 1 1\n")).unwrap_err().what.contains("long"));
        assert!(read(&format!("{stage}One\tsun\t0 1 0\t0\t1 1 1\n")).unwrap_err().what.contains("penumbra"));
        assert!(read(&format!("{stage}One\tsun\tmesh\t1\t1 1 1\n")).unwrap_err().what.contains("no painted body"));
        assert!(read(&format!("{stage}One\tportal\t0 1 0\t1\t1 1 1\n")).unwrap_err().what.contains("room"));
        assert!(read(&format!("{stage}One\tglow\t0 1 0\t1\t1 1 1\n")).unwrap_err().what.contains("unknown row"));
        let room = "One\tinterior\t\t\t\t\t\t60 120\n";
        assert!(read(&format!("{room}One\tsun\t0 1 0\t1\t1 1 1\n")).unwrap_err().what.contains("room"));
    }

    #[test]
    fn the_shipped_table_has_every_stage_of_the_audit() {
        let stages = shipped().unwrap();
        assert_eq!(stages.len(), 48);
        let of = |name: &str| stages.iter().find(|s| s.name == name).unwrap();
        assert!(of("FactoryGalaxy").interior && of("DarkRoomGalaxy").interior && of("LibraryRoom").interior);
        assert!(stages.iter().filter(|s| s.interior).all(|s| !s.portals.is_empty()));
        // What each room is measured against: the library's is the owner's fireside, the others stand as they were.
        assert_eq!(["FactoryGalaxy", "DarkRoomGalaxy", "LibraryRoom"].map(|n| of(n).exposure), [[45.0, 120.0], [20.0, 70.0], [100.0, 100.0]]);
        assert_eq!(of("HellProminenceGalaxy").bodies.iter().filter(|b| b.kind == Kind::LavaSun).count(), 2);
        assert_eq!(of("BattleShipGalaxy").bodies[0].kind, Kind::PlanetShine);
        assert_eq!(of("CocoonExGalaxy").bodies[0].toward, Toward::Mesh);
    }

    /// Where the player starts, the stage's sun or moon stands over the ground. Each open stage with one: the start's up
    /// as a run logged it ("[rt] the ground's up there"), and for a sun the cook finds in the sky, where it found it.
    const STARTS: &[(&str, [f64; 3], Option<[f64; 3]>)] = &[
        ("AstroGalaxy", [0.000, 1.000, 0.000], None),
        ("AstroDome", [0.000, 1.000, 0.000], None), // assumed: not logged
        ("HeavensDoorGalaxy", [-0.133, -0.940, -0.315], None),
        ("BreakDownPlanetGalaxy", [0.000, 1.000, 0.000], None),
        ("CannonFleetGalaxy", [-0.273, 0.948, -0.162], None),
        ("TransformationExGalaxy", [0.000, 1.000, 0.000], None),
        ("OceanPhantomCaveGalaxy", [0.000, 1.000, 0.000], None),
        ("CubeBubbleExLv2Galaxy", [0.000, 0.000, 1.000], None),
        ("EggStarGalaxy", [0.000, 1.000, 0.000], None),
        ("KoopaJrShipLv1Galaxy", [0.000, 1.000, 0.000], None),
        ("TriLegLv1Galaxy", [0.857, 0.290, -0.426], None),
        ("CocoonExGalaxy", [0.000, 1.000, 0.000], Some([-0.001, 0.505, -0.863])),
        ("FloaterOtaKingGalaxy", [-0.166, 0.551, 0.818], None),
        ("StarDustGalaxy", [0.000, 1.000, 0.000], None),
        ("SandClockGalaxy", [0.181, 0.897, 0.404], None),
        ("HeavenlyBeachGalaxy", [0.000, 1.000, 0.000], None),
        ("OceanRingGalaxy", [0.000, 1.000, 0.000], None),
        ("SurfingLv2Galaxy", [0.000, 1.000, 0.000], None),
        ("SurfingLv1Galaxy", [0.000, 1.000, 0.000], None),
        ("OceanFloaterLandGalaxy", [0.000, 1.000, 0.000], None),
        ("PhantomGalaxy", [0.002, -1.000, 0.001], None),
        ("TeresaMario2DGalaxy", [0.025, -0.996, -0.085], None),
        ("SkullSharkGalaxy", [0.010, 1.000, -0.015], Some([-0.343, 0.237, 0.909])),
        ("PeachCastleGardenGalaxy", [0.000, 1.000, 0.000], Some([-0.391, 0.877, -0.280])),
        ("PeachCastleFinalGalaxy", [0.000, 1.000, 0.000], Some([-0.391, 0.877, -0.280])),
        ("TearDropGalaxy", [0.038, 0.994, 0.101], Some([-0.884, 0.343, 0.316])),
        ("KoopaBattleVs3Galaxy", [0.000, 1.000, 0.000], Some([-0.884, 0.343, 0.316])),
        ("KoopaBattleVs2Galaxy", [0.000, 1.000, 0.000], Some([-0.624, 0.348, 0.700])),
        ("KoopaBattleVs1Galaxy", [-0.746, 0.626, 0.225], None),
        ("CosmosGardenGalaxy", [0.000, 1.000, 0.000], None),
        ("IceVolcanoGalaxy", [-0.087, 0.992, 0.087], Some([0.000, 1.000, 0.000])),
        ("SnowCapsuleGalaxy", [0.000, 0.918, 0.398], Some([0.000, 1.000, 0.000])),
        ("HoneyBeeKingdomGalaxy", [0.000, 1.000, 0.000], None),
        ("ReverseKingdomGalaxy", [0.000, 1.000, 0.000], Some([0.000, 1.000, 0.000])),
        ("HoneyBeeExGalaxy", [0.000, 1.000, 0.000], None), // assumed: not logged
        ("BeltConveyerExGalaxy", [0.000, 1.000, 0.000], Some([0.000, 1.000, 0.000])),
        ("TamakoroExLv1Galaxy", [0.000, 1.000, 0.000], Some([0.000, 1.000, 0.000])),
        ("TamakoroExLv2Galaxy", [0.000, 1.000, 0.000], Some([0.000, 1.000, 0.000])),
        ("CubeBubbleExLv1Galaxy", [0.000, 0.000, 1.000], None),
        ("FlipPanelExGalaxy", [0.000, 1.000, 0.000], None),
        ("FishTunnelGalaxy", [0.000, 1.000, 0.000], Some([0.512, 0.683, 0.522])), // assumed: not logged
        ("FileSelect", [0.000, 1.000, 0.000], None), // assumed: not logged
    ];

    /// The stages whose sun or moon stands less than 0.2 (the sine of 11.5 degrees) over the ground the player starts
    /// on, and those with no start written down.
    fn under_the_start(stages: &[Stage], starts: &[(&str, [f64; 3], Option<[f64; 3]>)]) -> Vec<String> {
        let mut out = Vec::new();
        // The epilogue is a cutscene nobody plays.
        for s in stages.iter().filter(|s| !s.interior && s.name != "EpilogueDemoStage") {
            for b in s.bodies.iter().filter(|b| b.kind.is_sun()) {
                let start = starts.iter().find(|x| x.0 == s.name);
                let toward = match b.toward {
                    Toward::At(v) => Some(v),
                    _ => start.and_then(|x| x.2),
                };
                let (Some(start), Some(toward)) = (start, toward) else {
                    out.push(format!("{}: no start written down to hold its {:?} against", s.name, b.kind));
                    continue;
                };
                let length = start.1.iter().map(|v| v * v).sum::<f64>().sqrt();
                let over = (0..3).map(|k| toward[k] * start.1[k] / length).sum::<f64>();
                if over < 0.2 {
                    out.push(format!("{}: its {:?} stands {over:.2} over the ground the player starts on", s.name, b.kind));
                }
            }
        }
        out
    }

    #[test]
    fn the_sun_stands_over_the_ground_the_player_starts_on() {
        assert_eq!(under_the_start(&shipped().unwrap(), STARTS), Vec::<String>::new());
        let below = read("One\tstage\t\t\t\torbit\t\t60 120\nOne\tsky-sun\t-0.6148 0.4898 -0.6182\t1\t1 1 1\n").unwrap();
        assert!(under_the_start(&below, &[("One", [0.0, 0.0, 1.0], None)])[0].contains("-0.62"), "planted: Bubble Blast's old sun");
        assert!(under_the_start(&below, &[])[0].contains("no start"), "planted: a stage nobody measured");
    }

    /// A lamp of rt_glow.tsv at the level that floods its hall (Ghostly's blue candle stands: walls and tiles lost their
    /// colours, the stone Bowser black).
    fn floods(table: &str) -> bool {
        table.lines().filter(|l| l.starts_with("phantomcandlestand\t")).all(|l| l.split('\t').nth(2).is_none_or(|v| v.trim().parse::<f32>().is_ok_and(|cd| cd > 60.0)))
    }

    #[test]
    fn the_blue_candle_stands_do_not_flood_their_hall() {
        assert!(!floods(include_str!("../../data/rt_glow.tsv")), "phantomcandlestand is above 60 candela, or has no row");
        assert!(floods("phantomcandlestand\t0.55 0.75 1.0\t150\n"), "planted: the level that flooded the hall");
    }

    /// Matter Splatter's light from above comes aslant from a small source: straight above and wide, a body's shadow lay
    /// under its own feet and hardly darkened the stone.
    fn hides_the_shadow(table: &str) -> bool {
        table.lines().filter(|l| l.starts_with("DarkRoomGalaxy\tportal\t")).any(|l| {
            let mut cells = l.split('\t').skip(2);
            let up = cells.next().and_then(|v| v.split_whitespace().nth(1)).and_then(|v| v.parse::<f32>().ok());
            let wide = cells.next().and_then(|v| v.trim().parse::<f32>().ok());
            up.is_none_or(|y| y > 0.9) || wide.is_none_or(|r| r > 10.0)
        })
    }

    /// A night stage's shaded side stays readable: its moon stands behind what the player first looks at, so the sides
    /// toward him get the lighting sky alone, and at the open least (0.22 of white) the ship's white porthole read dim grey.
    #[test]
    fn a_night_stages_shaded_side_is_readable() {
        let table = include_str!("../../data/celestial.tsv");
        let mut seen = 0;
        for line in table.lines() {
            let cells: Vec<&str> = line.split('\t').collect();
            if cells.len() < 11 || cells[1] != "stage" || !cells[10].starts_with("night") {
                continue;
            }
            seen += 1;
            let white: f32 = cells[7].split_whitespace().next().and_then(|v| v.parse().ok()).unwrap_or(f32::MAX);
            let lighting: f32 = cells[9].trim().parse().unwrap_or(0.0);
            assert!(lighting >= 0.35 * white, "{}: the lighting sky's least is under a third of its white", cells[0]);
        }
        assert!(seen >= 3, "the night stages are read: {seen}");
    }

    #[test]
    fn matter_splatters_light_casts_a_shadow_that_reads() {
        let table = include_str!("../../data/celestial.tsv");
        assert!(table.contains("DarkRoomGalaxy\tportal\t"), "the room has its light from above");
        assert!(!hides_the_shadow(table), "the light from above stands too high or is too wide for a shadow to read");
        assert!(hides_the_shadow("DarkRoomGalaxy\tportal\t0 0.97 0.2431\t20\t14 15 14\n"), "planted: the soft light straight above");
    }
}
