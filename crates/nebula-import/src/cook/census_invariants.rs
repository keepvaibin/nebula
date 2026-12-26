//! The census of the game's surfaces and the fifteen rules it must pass (C-01 to C-15): run over the whole disc, and a
//! cook that breaks one fails.

use super::celestial::{self, Painted, SkyBodies};
use super::debake::{self, luma, srgb_to_linear, Cleaned, V3};
use super::debake_map::{clean_model, Art, At, How, Laid, MapState};
use super::materials_table::{self, ArtColour, Family, Materials, ParticleKind, ParticleLight, Particles, Row, State, Substance, Substances, Surface, Transport};
use super::model_ir::{self, MaterialIr, ModelIr};
use super::pbr_pack::{self, Pack};
use super::programs::{Registers, Written};
use super::table::{column_hash, Cell, TableIr};
use super::art_split::{self, Cover, Review, Split};
use super::Stats;
use anyhow::{bail, Context, Result};
use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::path::Path;
use std::sync::{mpsc, Mutex};

/// Every file of the disc, under a budget of its own: the count of a walk is not the next one's.
pub(super) fn walk(disc: &Path, visit: &mut dyn FnMut(&str, Vec<u8>) -> Result<()>) -> Result<()> {
    let _own = super::budget::scope(super::budget::MOD_FILE);
    super::programs::walk_files(disc, visit)
}

/// Every model of the disc read once and given to `visit`, many at a time; what it makes comes back in the order of the
/// files' names, the same on every run. A file that is no model is left out; one that cannot be read is an error.
pub fn each_model<T: Send>(disc: &Path, visit: &(dyn Fn(&str, u64, &ModelIr) -> T + Sync)) -> Result<Vec<T>> {
    let threads = super::workers::threads(usize::MAX);
    let (send, take) = mpsc::sync_channel::<(String, Vec<u8>)>(threads * 4);
    let take = Mutex::new(take);
    let made = Mutex::new(Vec::<(String, Result<T>)>::new());
    let failed = std::sync::atomic::AtomicBool::new(false);
    let reader = || loop {
        let next = take.lock().unwrap().recv();
        let Ok((name, bytes)) = next else { return };
        // What was in line when the walk failed is not read.
        if failed.load(std::sync::atomic::Ordering::SeqCst) {
            return;
        }
        let _own = super::budget::scope(super::budget::MOD_FILE);
        let mut stats = Stats::default();
        let one = model_ir::read_file(&bytes, model_ir::Source::of(&bytes), &mut stats)
            .with_context(|| name.clone())
            .map(|ir| visit(&name, super::texture::xxh64(&bytes), &ir));
        made.lock().unwrap().push((name, one));
    };
    // The line's sending end is the leading side's own: however that ends, the readers' line ends with it.
    super::workers::crew(
        threads,
        || reader,
        || {
            let send = send;
            let walked = walk(disc, &mut |name, bytes| {
                let table = model_ir::Source::of(&bytes) == model_ir::Source::Table;
                // C-13: the file's kind, by its ending.
                if table || name.to_ascii_lowercase().ends_with(".brk") || bytes.starts_with(b"RLYT") {
                    return Ok(());
                }
                send.send((name.to_string(), bytes)).ok().context("the census's threads are gone")
            });
            failed.store(walked.is_err(), std::sync::atomic::Ordering::SeqCst);
            walked
        },
    )?;
    let mut made = made.into_inner().unwrap();
    made.sort_by(|a, b| a.0.cmp(&b.0));
    made.into_iter().map(|m| m.1).collect()
}

/// An effect the game's own table starts on a model by itself (AutoEffectList): the model (its GroupName), the name the
/// effect goes by there, and the emitters it starts.
#[derive(Clone, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub struct Started {
    pub group: String,
    pub unique: String,
    pub particles: Vec<String>,
}

/// The game's particles: every emitter by name, and what the game starts on its models.
pub struct Emitters {
    pub particles: super::particles::ParticleIr,
    pub names: HashMap<String, u32>,
    pub started: Vec<Started>,
}

/// The emitters an EffectName starts (effects.md section 7): a list of exact names where it has a space or ends in two
/// digits, else the numbered ones from `<name>00` on.
pub fn emitters_of(effect: &str, names: &HashMap<String, u32>) -> Vec<String> {
    let b = effect.as_bytes();
    let numbered = !b.contains(&b' ') && !(b.len() >= 2 && b[b.len() - 2..].iter().all(u8::is_ascii_digit));
    if numbered {
        (0..100).map(|n| format!("{effect}{n:02}")).take_while(|n| names.contains_key(n)).collect()
    } else {
        effect.split(' ').filter(|w| names.contains_key(*w)).map(str::to_string).collect()
    }
}

pub fn emitters(disc: &Path) -> Result<Emitters> {
    let (mut particles, mut names, mut table) = (None, None, None);
    walk(disc, &mut |path, bytes| {
        let path = path.trim_start_matches('/');
        if path.eq_ignore_ascii_case(super::effects::PARTICLES) {
            particles = Some(super::particles::read_jpc(&bytes, &mut Stats::default())?);
        } else if path.eq_ignore_ascii_case(super::effects::PARTICLE_NAMES) {
            names = TableIr::from_bcsv(&bytes)?;
        } else if path.eq_ignore_ascii_case(super::effects::EFFECT_TABLE) {
            table = TableIr::from_bcsv(&bytes)?;
        }
        Ok(())
    })?;
    let particles = particles.context("the disc has no Particles.jpc")?;
    let names = super::particle_json::names_index(&names.context("the disc has no ParticleNames")?.to_ntbl())?;
    let table = table.context("the disc has no AutoEffectList")?;
    let text = |row: &[Cell], column: &str| -> Result<String> {
        let k = table.columns.iter().position(|c| c.hash == column_hash(column)).with_context(|| format!("AutoEffectList has no {column}"))?;
        Ok(match &row[k] {
            Cell::Text(t) => String::from_utf8_lossy(t).into_owned(),
            Cell::Bits(_) => String::new(),
        })
    };
    let mut started = table
        .rows
        .iter()
        .map(|row| Ok(Started { group: text(row, "GroupName")?, unique: text(row, "UniqueName")?, particles: emitters_of(&text(row, "EffectName")?, &names) }))
        .collect::<Result<Vec<_>>>()?;
    started.sort();
    Ok(Emitters { particles, names, started })
}

/// Every table of the disc, in the walk's order.
pub fn each_table(disc: &Path, visit: &mut dyn FnMut(&str, &TableIr)) -> Result<()> {
    walk(disc, &mut |name, bytes| {
        if model_ir::Source::of(&bytes) == model_ir::Source::Table || super::table::is_bcsv(&bytes) {
            if let Some(t) = TableIr::from_bcsv(&bytes).ok().flatten() {
                visit(name, &t);
            }
        }
        Ok(())
    })
}

/// One surface of the disc: a material of a model, split, cleaned and looked up.
#[derive(Clone, Debug)]
pub struct Fact {
    pub model: String,
    pub material: String,
    pub signature: u64,
    pub cover: Cover,
    /// Why it could not be split; None: it was.
    pub unsplit: Option<String>,
    /// How many looks by the view can still be reached from what a renderer reads.
    pub view: usize,
    pub review: BTreeSet<Review>,
    pub how: How,
    pub before: f64,
    pub after: f64,
    pub within: f64,
    /// The mean colour as the disc has it at full light and as the cook leaves it, linear.
    pub painted: V3,
    pub albedo: V3,
    pub varies: bool,
    pub area: f64,
    /// For a surface that gives light: its mean radiance as the eye sees it, and as its triangles' light list sends it.
    pub shown: V3,
    pub cast: V3,
    /// Whether a clip of the game moves a colour it reads.
    pub pulse: bool,
    /// Whether its colour reads a register, a constant or a material colour: what the game sets there as it runs reaches
    /// the tracer's records (rt_records.cpp rt_record_live).
    pub live: bool,
    /// What the game file holds of this surface (`finish`); None: the rules judge what the tables make of it.
    pub finished: Option<Finished>,
}

/// A surface as the game file holds it: what the renderer reads, after everything the cook lays over its substance.
#[derive(Clone, Copy, Debug)]
pub struct Finished {
    /// Its record's place in the section.
    pub record: u32,
    pub surface: Surface,
    /// The mean colour its record shows over its model, linear: what a metal reflects and a body keeps.
    pub colour: V3,
}

/// What the rules look at: the disc's surfaces, stages, skies and particles.
#[derive(Clone, Debug, Default)]
pub struct Corpus {
    pub surfaces: Vec<Fact>,
    pub stages: BTreeSet<String>,
    pub skies: SkyBodies,
    pub emitters: BTreeSet<String>,
    pub started: Vec<Started>,
    /// Drawn surfaces the game file holds no record of.
    pub lost: Vec<String>,
}

/// The tables the rules hold the disc to.
pub struct Tables {
    pub substances: Substances,
    pub materials: Materials,
    pub particles: Particles,
    pub celestial: Vec<celestial::Stage>,
    /// A light painted over every surface: 0 in the game (C-15's planted fault sets it).
    pub floor: f32,
}

pub fn shipped() -> Result<Tables> {
    let materials_table::Shipped { substances, materials, particles } = materials_table::shipped()?;
    Ok(Tables { substances, materials, particles, celestial: celestial::shipped()?, floor: 0.0 })
}

impl Tables {
    pub fn of(&self, f: &Fact) -> Option<(&Row, &Substance)> {
        let row = self.materials.row(f.signature, &f.model, &f.material)?;
        Some((row, self.substances.get(&row.substance)?))
    }
}

/// Whether a substance gives light as a lamp does: what the light list is made for. A mark and a sky only show.
fn shines(s: &Substance) -> bool {
    matches!(s.family, Family::Lava | Family::Star | Family::Light) && s.drawn
}

/// The mean albedo a substance keeps its art in; None: its art is light, or is not drawn, and stays as it is.
pub(super) fn albedo_range(s: &Substance) -> Option<[f64; 2]> {
    let lit = s.drawn && !shines(s) && !matches!(s.family, Family::Mark | Family::Sky);
    lit.then(|| s.albedo.map(f64::from))
}

/// Whether a clip of the game moves a colour the surface reads.
pub(super) fn pulses(m: &MaterialIr, split: &Split, written: &Written) -> bool {
    let (still, moved) = (Registers::of(m), written.registers(m));
    split.rows().keys().any(|r| match *r {
        art_split::Row::Register(n, 3) => still.alpha[usize::from(n)] != moved.alpha[usize::from(n)],
        art_split::Row::Register(n, _) => still.color[usize::from(n)] != moved.color[usize::from(n)],
        _ => false,
    })
}

/// A triangle of a glowing surface as a light: its shape, its corners, its area and its mean radiance, the surface's
/// emission at its art's white as 1.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct LightTriangle {
    pub shape: usize,
    pub corner: [usize; 3],
    pub area: f64,
    pub radiance: V3,
}

/// The light a surface gives as its triangles: each read at points of its own, more the larger its share of the
/// surface, so a lamp painted in a corner of a panel lights from that corner.
pub fn light_list(art: &Art, material: usize) -> Vec<LightTriangle> {
    let mut out = Vec::new();
    for shape in art.laid.shapes_of(material) {
        let posed = &art.laid.posed[shape];
        for t in posed.indices.chunks_exact(3) {
            let corner = [0, 1, 2].map(|k: usize| t[k] as usize);
            let side = |a: usize| [0, 1, 2].map(|k: usize| posed.positions[corner[a]][k] - posed.positions[corner[0]][k]);
            let face = debake::cross(side(1), side(2));
            let area = debake::dot(face, face).sqrt() / 2.0;
            if area > 0.0 {
                out.push(LightTriangle { shape, corner, area, radiance: [0.0; 3] });
            }
        }
    }
    let whole: f64 = out.iter().map(|t| t.area).sum();
    for t in &mut out {
        let rows = ((32768.0 * t.area / whole).sqrt().ceil() as usize).clamp(3, 181);
        let (mut sum, mut count) = ([0.0; 3], 0.0);
        for i in 0..rows {
            for j in 0..rows - i {
                for flip in [false, true] {
                    // The middles of the small triangles a triangle divides into.
                    let third = if flip { 2.0 / 3.0 } else { 1.0 / 3.0 };
                    let (a, b) = ((i as f64 + third) / rows as f64, (j as f64 + third) / rows as f64);
                    if a + b < 1.0 {
                        let c = radiance(art, t.shape, &At { corner: t.corner, share: [1.0 - a - b, a, b] });
                        (0..3).for_each(|k| sum[k] += c[k]);
                        count += 1.0;
                    }
                }
            }
        }
        t.radiance = sum.map(|v| v / count);
    }
    out
}

/// What a glowing surface sends from a point: its art's colour, and its alpha's share of it where the picture blends.
fn radiance(art: &Art, shape: usize, at: &At) -> V3 {
    let [r, g, b, a] = art.show(shape, at, false);
    let a = match art.split.cover {
        Cover::Opaque => 1.0,
        Cover::Cutout => f64::from(u8::from(a >= 0.5)),
        _ => a.clamp(0.0, 1.0),
    };
    [r, g, b].map(|v| srgb_to_linear(v.clamp(0.0, 1.0)) * a)
}

/// The clips of the disc: which colours, maps and pictures move, as the cook gathers them.
pub(super) fn written(disc: &Path) -> Result<Written> {
    let mut out = Written::default();
    walk(disc, &mut |name, bytes| {
        // C-13: the file's kind, by its ending.
        let lower = name.to_ascii_lowercase();
        if lower.ends_with(".brk") {
            out.add(name, &super::clip::read(&bytes).with_context(|| name.to_string())?);
        } else if lower.ends_with(".btk") || lower.ends_with(".btp") {
            out.add_moves(name, &super::clip::read(&bytes).with_context(|| name.to_string())?);
        }
        Ok(())
    })?;
    Ok(out)
}

/// A file's model name as the game and the tables have it.
pub(super) fn stem(file: &str) -> String {
    let name = file.rsplit('/').next().unwrap_or(file);
    name.rsplit_once('.').map_or(name, |s| s.0).to_lowercase()
}

/// Every surface of a model, read by the tables.
pub(super) fn laid_facts(model: &str, laid: &Laid, tables: &Tables, written: &Written) -> Vec<Fact> {
    let ir = laid.ir;
    let splits: Vec<Result<Split, String>> = ir.materials.iter().map(art_split::split).collect();
    let kept: Vec<Option<Split>> = splits.iter().map(|s| s.as_ref().ok().cloned()).collect();
    let signatures: Vec<u64> = ir.materials.iter().zip(&kept).map(|(m, s)| s.as_ref().map_or(0, |s| laid.signature(m, s).0)).collect();
    let substance = |i: usize| -> Option<&Substance> {
        tables.materials.row(signatures[i], model, &ir.materials[i].name).and_then(|r| tables.substances.get(&r.substance))
    };
    let range = |i: usize| albedo_range(substance(i)?);
    let clean = clean_model(laid, &kept, &range);
    let mut out = Vec::new();
    for (i, m) in ir.materials.iter().enumerate() {
        let c = &clean[i];
        let mut fact = Fact {
            model: model.to_string(),
            material: m.name.clone(),
            signature: signatures[i],
            cover: Cover::of(m),
            unsplit: splits[i].as_ref().err().cloned(),
            view: 0,
            review: BTreeSet::new(),
            how: c.how,
            before: c.before,
            after: c.after,
            within: c.within,
            painted: c.painted,
            albedo: c.albedo,
            varies: c.varies,
            area: 0.0,
            shown: [0.0; 3],
            cast: [0.0; 3],
            pulse: false,
            live: false,
            finished: None,
        };
        if let Some(split) = &kept[i] {
            fact.view = split.reachable_view();
            fact.review = split.review.clone();
            fact.pulse = pulses(m, split, written);
            split.art[..3].iter().for_each(|&id| split.full.walk(id, &mut |n| fact.live |= matches!(n, art_split::Node::Row(_))));
            let art = Art { laid, m, split };
            let lit = substance(i).is_some_and(shines);
            let (points, area) = art.points(i, if lit { 1 << 16 } else { 8192 });
            fact.area = area;
            if lit && !points.is_empty() {
                for (shape, at) in &points {
                    let c = radiance(&art, *shape, at);
                    (0..3).for_each(|k| fact.shown[k] += c[k] / points.len() as f64);
                }
                for t in light_list(&art, i) {
                    (0..3).for_each(|k| fact.cast[k] += t.radiance[k] * t.area / area);
                }
            }
        }
        out.push(fact);
    }
    out
}

/// The stages the game loads: each has its scenario table, StageData/<stage>/<stage>Scenario.arc.
pub(super) fn stages(disc: &Path) -> Result<BTreeSet<String>> {
    let mut out = BTreeSet::new();
    walk(disc, &mut |name, _| {
        out.extend(stage_of(name));
        Ok(())
    })?;
    Ok(out)
}

/// The stage whose scenario table a file is.
pub(super) fn stage_of(name: &str) -> Option<String> {
    let mut parts = name.trim_start_matches('/').split('/');
    let (folder, stage, archive) = (parts.next()?, parts.next()?, parts.next()?);
    (folder.eq_ignore_ascii_case("StageData") && archive.eq_ignore_ascii_case(&format!("{stage}Scenario.arc"))).then(|| stage.to_string())
}

/// Lays beside each surface of a model the record the game file holds of it (`key`: the model's in the file's uses).
/// A drawn surface with no record there stays as the tables make it, and is named.
pub(super) fn finish(facts: &mut [Fact], laid: &Laid, tables: &Tables, pack: &Pack, key: u64, written: &Written) -> Vec<String> {
    let mut lost = Vec::new();
    let Some(model) = facts.first().map(|f| f.model.clone()) else { return lost };
    // A model the cook refuses has no surface in the file (C-01).
    let gains = pbr_pack::cooked_stops(&model, laid, tables, written).unwrap_or_default();
    for (i, (fact, m)) in facts.iter_mut().zip(&laid.ir.materials).enumerate() {
        let Some((_, substance)) = tables.of(fact).filter(|r| r.1.drawn) else { continue };
        let Ok(split) = art_split::split(m) else { continue };
        let found = pack.uses.binary_search_by_key(&(key, i as u32), |u| (u.model, u.material)).ok().map(|at| pack.uses[at].record);
        let one = found.and_then(|record| {
            let surface = pack.records.get(record as usize)?.unpack();
            let share = super::pack_tables::debake_share(&model, &m.name);
            let colour = pbr_pack::finished_colour(&Art { laid, m, split: &split }, i, &surface, &pack.maps, albedo_range(substance).is_some(), &gains, share)?;
            Some(Finished { record, surface, colour })
        });
        match one {
            Some(one) => fact.finished = Some(one),
            None => lost.push(called(fact)),
        }
    }
    lost
}

/// Reads the whole disc by the tables.
pub fn corpus(disc: &Path, tables: &Tables) -> Result<Corpus> {
    corpus_of(disc, tables, None)
}

/// The same with the game file's surfaces beside the disc's: the rules then judge the finished ones.
pub fn corpus_of(disc: &Path, tables: &Tables, pack: Option<&Pack>) -> Result<Corpus> {
    let written = written(disc)?;
    let skies: BTreeSet<&str> = tables.celestial.iter().flat_map(|s| s.bodies.iter()).filter_map(|b| b.painted.as_ref()).map(|p| p.model.as_str()).collect();
    let made = each_model(disc, &|file, hash, ir| -> Result<(Vec<Fact>, SkyBodies, Vec<String>)> {
        let model = stem(file);
        let mut bodies = SkyBodies::new();
        let laid = Laid::new(ir).with_context(|| file.to_string())?;
        if skies.contains(model.as_str()) {
            for (i, m) in ir.materials.iter().enumerate() {
                if let Some(seen) = celestial::seen(&laid, i) {
                    bodies.insert(Painted { model: model.clone(), material: m.name.clone() }, seen);
                }
            }
        }
        let mut facts = laid_facts(&model, &laid, tables, &written);
        let lost = pack.map_or_else(Vec::new, |pack| finish(&mut facts, &laid, tables, pack, pbr_pack::model_key(&model, hash), &written));
        Ok((facts, bodies, lost))
    })?;
    let mut out = Corpus::default();
    for one in made {
        let (facts, bodies, lost) = one?;
        out.surfaces.extend(facts);
        out.skies.extend(bodies);
        out.lost.extend(lost);
    }
    out.stages = stages(disc)?;
    let game = emitters(disc)?;
    out.emitters = game.names.into_keys().collect();
    out.started = game.started;
    Ok(out)
}

/// A rule's outcome.
#[derive(Clone, Debug)]
pub struct Verdict {
    pub id: &'static str,
    pub what: &'static str,
    pub checked: usize,
    /// What breaks it: the cook stops on one.
    pub failures: Vec<String>,
    /// The surface, emitter or line each failure is of, in the same order: what a list of known faults names.
    pub broken: Vec<String>,
    /// What passes and is listed all the same, with why.
    pub review: Vec<String>,
}

impl Verdict {
    fn new(id: &'static str, what: &'static str) -> Verdict {
        Verdict { id, what, checked: 0, failures: Vec::new(), broken: Vec::new(), review: Vec::new() }
    }
    fn fail(&mut self, of: impl Into<String>, why: String) {
        self.broken.push(of.into());
        self.failures.push(why);
    }
    pub fn passed(&self) -> usize {
        self.checked.saturating_sub(self.failures.len())
    }
}

/// The cook's gate: an error that names every broken rule.
pub fn gate(verdicts: &[Verdict]) -> Result<()> {
    let broken: Vec<String> = verdicts
        .iter()
        .filter(|v| !v.failures.is_empty())
        .map(|v| format!("{} ({}): {} of {}: {}", v.id, v.what, v.failures.len(), v.checked, v.failures.iter().take(8).cloned().collect::<Vec<_>>().join("; ")))
        .collect();
    if !broken.is_empty() {
        bail!("the surface census fails:\n{}", broken.join("\n"));
    }
    Ok(())
}

/// The least a metal reflects straight on (C-07).
const METAL_LEAST: f64 = 0.4;
/// The one metal under it: its black oxide coat is what reflects (substances.tsv "gunmetal").
const DARK_METAL: (&str, f64) = ("gunmetal", 0.2);
/// The reflectance a dielectric's index gives: the lowest is clear ice's, the highest a bright gem's (C-07).
pub const DIELECTRIC_F0: [f32; 2] = [0.0175, 0.08];
/// Paint with every channel under this is black: there is no colour in it to lift, and it needs a reason.
const BLACK: f64 = 0.002;
/// The most saturation the split may take from a skin (C-08): over the disc it takes at most 0.10, and a clamp a channel
/// at a time took 0.12 to 0.90 from every face of the game.
const HUE_LOST: f64 = 0.12;
/// A skin whose brightest channel is under the one and whose saturation is under the other is dark and grey.
const GREY_SKIN: f64 = 0.25;
const GREY_SATURATION: f64 = 0.2;
/// The furnace's floor where nothing absorbs, and its ceiling.
pub const FURNACE: [f32; 2] = [0.98, 1.0];

/// The game's own endings for a model's coarse copies (Game/Util/LodCtrl: `<Model>Middle`, `<Model>Low`).
// C-13: the game's file convention, and no guess about what a thing is made of.
const LOD_FILES: [&str; 2] = ["middle", "low"];

/// The fifteen rules over a corpus. `sources` are the texts C-13 reads: name and contents.
pub fn judge(corpus: &Corpus, tables: &Tables, sources: &[(&str, &str)]) -> Vec<Verdict> {
    let mut c: Vec<Verdict> = [
        ("C-01", "every signature has one verified row"),
        ("C-02", "one signature is one surface"),
        ("C-03", "a coarse model is made of what its full one is"),
        ("C-04", "no look by the view can be reached"),
        ("C-05", "the clean colour does not follow the bind normal"),
        ("C-06", "a soft or living thing is no glass and no metal"),
        ("C-07", "a metal has its reflectance, all else its index"),
        ("C-08", "albedo lies between 0.02 and 0.90, and skin keeps its colour"),
        ("C-09", "a surface lights by what it shows"),
        ("C-10", "nothing drawn is a painted reflection alone"),
        ("C-11", "smooth ground is wet, coated or polished; grass, snow and sand are matt"),
        ("C-12", "every emitter is of a substance and lights once"),
        ("C-13", "no rule reads a name"),
        ("C-14", "every stage has its sky's bodies"),
        ("C-15", "no surface gives back more light than it takes"),
    ]
    .into_iter()
    .map(|(id, what)| Verdict::new(id, what))
    .collect();
    by_signature(corpus, tables, &mut c);
    let by_place: HashMap<(&str, &str), &Fact> = corpus.surfaces.iter().map(|f| ((f.model.as_str(), f.material.as_str()), f)).collect();
    for f in &corpus.surfaces {
        one_surface(f, tables, &by_place, &mut c);
    }
    particles(corpus, tables, &mut c[11]);
    for (file, text) in sources {
        let (lines, faults) = name_rules(text);
        c[12].checked += lines;
        faults.into_iter().for_each(|(line, l)| c[12].fail(format!("{file}: {l}"), format!("{file}:{line}: {l}")));
    }
    c[13].checked = corpus.stages.len();
    for fault in celestial::faults(&tables.celestial, &corpus.stages, &corpus.skies) {
        c[13].fail(fault.clone(), fault);
    }
    match corpus.surfaces.iter().any(|f| f.finished.is_some()) {
        true => finished_furnace(corpus, tables, &mut c[14]),
        false => furnace(tables, &mut c[14]),
    }
    for of in &corpus.lost {
        c[0].fail(of.clone(), format!("{of}: the game file holds no surface of it"));
    }
    c
}

fn called(f: &Fact) -> String {
    format!("{}/{}", f.model, f.material)
}

/// C-01 and C-02.
fn by_signature(corpus: &Corpus, tables: &Tables, c: &mut [Verdict]) {
    let mut groups: BTreeMap<u64, Vec<&Fact>> = BTreeMap::new();
    corpus.surfaces.iter().filter(|f| f.unsplit.is_none()).for_each(|f| groups.entry(f.signature).or_default().push(f));
    for (signature, facts) in &groups {
        c[0].checked += 1;
        c[1].checked += 1;
        if let Some(f) = facts.iter().find(|f| tables.of(f).is_none()) {
            c[0].fail(called(f), format!("{signature:016x} {} has no row", called(f)));
        } else if let Some(f) = facts.iter().find(|f| tables.of(f).is_some_and(|r| r.0.state != State::Verified)) {
            c[0].fail(called(f), format!("{signature:016x} {} is only proposed", called(f)));
        }
        let rows: BTreeMap<&str, (&Row, &Fact)> = facts.iter().filter_map(|f| tables.of(f).map(|(r, _)| (r.only.as_str(), (r, *f)))).collect();
        // The signature's own row comes first: its `only` is empty.
        let Some((first, _)) = rows.values().next() else { continue };
        let unlike: Vec<&(&Row, &Fact)> = rows.values().filter(|r| (&r.0.substance, &r.0.set) != (&first.substance, &first.set)).collect();
        if let Some((_, f)) = unlike.iter().find(|r| r.0.reason.is_empty()) {
            c[1].fail(called(f), format!("{signature:016x} is two surfaces, and {} gives no reason", called(f)));
        }
        c[1].review.extend(unlike.iter().filter(|r| !r.0.reason.is_empty()).map(|(r, f)| format!("{} {}: {}", called(f), r.substance, r.reason)));
    }
    for r in tables.materials.iter().filter(|r| !groups.contains_key(&r.signature)) {
        c[0].fail(format!("{:016x}", r.signature), format!("{:016x} (line {}) is on no surface of the disc", r.signature, r.line));
    }
}

/// What must never shine (C-11), and the least roughness it has.
const SOFT: [&str; 7] = ["grass", "snow", "sand", "earth", "petal", "felt", "fur"];
const SOFT_LEAST: f32 = 0.7;

/// C-03 to C-11, a surface at a time.
fn one_surface(f: &Fact, tables: &Tables, by_place: &HashMap<(&str, &str), &Fact>, c: &mut [Verdict]) {
    let what = called(f);
    c[3].checked += 1;
    match &f.unsplit {
        Some(why) => c[3].fail(&what, format!("{what} could not be split: {why}")),
        None if f.view > 0 => c[3].fail(&what, format!("{what}: {} looks by the view", f.view)),
        None => c[3].review.extend(f.review.iter().map(|r| format!("{what}: {}", r.text()))),
    }
    let Some((row, s)) = tables.of(f) else { return };
    let excused = |rule: u8| row.excused.contains(&rule);
    // The finished surface where the game file is read; else what the substance and the row make of it.
    let surface = f.finished.map_or_else(|| materials_table::surface(row, s, ArtColour::MAP), |d| d.surface);
    let colour = f.finished.map_or(f.albedo, |d| d.colour);

    // C-03: a coarse copy stands beside its model under the game's own ending.
    // C-13: the ending is the game's file convention (LOD_FILES).
    let full = LOD_FILES.into_iter().find_map(|end| f.model.strip_suffix(end));
    if let Some((g, (other, _))) = full.and_then(|full| by_place.get(&(full, f.material.as_str()))).and_then(|g| Some((g, tables.of(g)?))) {
        c[2].checked += 1;
        if other.substance != row.substance {
            if excused(3) || other.excused.contains(&3) {
                c[2].review.push(format!("{what}: {}", if excused(3) { &row.reason } else { &other.reason }));
            } else {
                c[2].fail(&what, format!("{what} is {}, {} is {}", row.substance, called(g), other.substance));
            }
        }
    }
    if !s.drawn {
        return;
    }

    if f.how != How::Kept {
        c[4].checked += 1;
        match f.how {
            How::Vertex(Cleaned::Left) | How::Map(MapState::Left) if !excused(5) => {
                c[4].fail(&what, format!("{what}: {:.3} of its brightness still follows its sides", f.after))
            }
            How::Vertex(Cleaned::Left) | How::Map(MapState::Left) => c[4].review.push(format!("{what} {:.3}: {}", f.after, row.reason)),
            How::Vertex(Cleaned::TintBySide) | How::Map(MapState::TintBySide) => {
                c[4].review.push(format!("{what}: {:.3} by its tints, {:.3} within each", f.after, f.within))
            }
            How::Vertex(Cleaned::Flat) => c[4].review.push(format!("{what}: its whole brightness was taken for light")),
            _ => {}
        }
    }

    if matches!(
        s.family,
        Family::Leaf | Family::Membrane | Family::Cloth | Family::Skin | Family::Hair | Family::Fur | Family::Food | Family::Ghost | Family::Eye | Family::Shell
    ) {
        c[5].checked += 1;
        if surface.transport == Transport::Solid || surface.metalness > 0.0 || surface.f0_from_art {
            c[5].fail(&what, format!("{what}: {}, of family {:?}, as glass or metal", row.substance, s.family));
        }
    }

    c[6].checked += 1;
    if surface.metalness > 0.0 {
        let least = if row.substance == DARK_METAL.0 { DARK_METAL.1 } else { METAL_LEAST };
        if !surface.f0_from_art && luma(surface.f0.map(f64::from)) < least {
            c[6].fail(&what, format!("{what}: {} is a metal with no reflectance of its own", row.substance));
        } else if surface.f0_from_art && !(row.set.f0_paint && f.finished.is_none()) && luma(colour) < METAL_LEAST {
            // f0=paint is the corners' paint, which the disc's art does not show: the finished file is judged for it.
            // A metal that takes its colour from the paint reflects what the paint keeps, and no less is asked of it.
            let said = format!("{what}: {} takes its reflectance from its paint, {:.3}", row.substance, luma(colour));
            if excused(7) {
                c[6].review.push(format!("{said}: {}", row.reason));
            } else {
                c[6].fail(&what, said);
            }
        }
    } else {
        let f0 = ((surface.ior - 1.0) / (surface.ior + 1.0)).powi(2);
        if !(DIELECTRIC_F0[0]..=DIELECTRIC_F0[1]).contains(&f0) {
            c[6].fail(&what, format!("{what}: {} reflects {f0:.4} straight on", row.substance));
        }
    }

    if !shines(s) && !matches!(s.family, Family::Mark | Family::Sky) && surface.metalness == 0.0 {
        albedo_rule(f, row, &surface, colour, &what, &mut c[7]);
        colour_rule(f, row, s, colour, &what, &mut c[7]);
    }
    if shines(s) && f.area > 0.0 {
        light_rule(f, row, s, f.finished.map(|d| d.surface), &what, &mut c[8]);
    }

    c[9].checked += 1;
    if f.review.contains(&Review::OnlyView) && row.set.albedo.is_none() && row.set.through.is_none() {
        // A metal is its reflectance, and shows the place it stands in by it.
        if surface.metalness > 0.0 && (!surface.f0_from_art || row.set.f0_paint) {
            c[9].review.push(format!("{what}: {}, by the metal's own reflectance", row.substance));
        } else {
            c[9].fail(&what, format!("{what}: {} with nothing of its own to show", row.substance));
        }
    }

    if matches!(s.family, Family::Earth | Family::Stone | Family::Wood) {
        c[10].checked += 1;
        if surface.roughness < 0.35 && surface.coat <= 0.0 && !surface.wet_mask {
            if excused(11) {
                c[10].review.push(format!("{what}: {}", row.reason));
            } else {
                c[10].fail(&what, format!("{what}: {} at roughness {:.2}, dry and bare", row.substance, surface.roughness));
            }
        }
    }
    // Blades, grains, flakes and hairs have no skin a light could gleam on, and no reason excuses one: grass or snow that
    // shines is a fault to be seen at once. What is wet has a substance of its own (mud-wet, rock-wet).
    if SOFT.contains(&row.substance.as_str()) {
        c[10].checked += 1;
        if surface.roughness < SOFT_LEAST || surface.coat > 0.0 || surface.metalness > 0.0 {
            c[10].fail(&what, format!("{what}: {} at roughness {:.2} and coat {:.2}, and it must be matt", row.substance, surface.roughness, surface.coat));
        }
    }
}

/// C-08.
fn albedo_rule(f: &Fact, row: &Row, surface: &Surface, colour: V3, what: &str, v: &mut Verdict) {
    v.checked += 1;
    let given = row.set.albedo.map(|a| a.map(f64::from));
    // A clear body shows what it lets through; its albedo is of what little it scatters, and a solid has none.
    let clear = surface.transport == Transport::Solid || (surface.transport != Transport::Opaque && row.set.through.is_some());
    let through = luma(surface.through.map(f64::from));
    if given.is_none() && (clear || (surface.transport == Transport::Thin && through >= 0.5)) {
        if through < 0.02 {
            v.fail(what, format!("{what}: {} that lets nothing through and is black", row.substance));
        }
        return;
    }
    let excused = row.excused.contains(&8);
    // A finished surface's colour is its record's, a row's own colour in it.
    let albedo = if f.finished.is_some() { colour } else { given.unwrap_or(colour) };
    let (dark, bright) = (luma(albedo), albedo.iter().fold(0.0f64, |a, &v| a.max(v)));
    let fault = if given.is_none() && f.painted.iter().all(|&v| v < BLACK) {
        "black on the disc".to_string()
    } else if given.is_none() && !f.varies && luma(f.painted) > 0.9 && surface.transport == Transport::Opaque && bright > 0.9005 {
        "one plain white".to_string()
    } else if dark < 0.0199 || bright > 0.9005 {
        let cleaned = f.finished.map_or_else(String::new, |_| format!(" in the game file, {:.4} {:.4} {:.4} cleaned", f.albedo[0], f.albedo[1], f.albedo[2]));
        format!("a mean albedo of {:.4} {:.4} {:.4}{cleaned}", albedo[0], albedo[1], albedo[2])
    } else {
        return;
    };
    if excused {
        v.review.push(format!("{what}, {fault}: {}", row.reason));
    } else {
        v.fail(what, format!("{what}: {fault}, and no reason"));
    }
}

/// C-08, for what must never go grey. No reason excuses a fault here.
///
/// Skin keeps the colour it is painted: the split may take the light out of it, never the red. Mario's face is
/// clamp(2 (light + paint)) at full light, and cut off a channel at a time its red stopped at 1 while its green and blue
/// came up to it: his eyelids were cooked (0.80, 0.78, 0.60) from a paint of (0.80, 0.52, 0.44), and the tracer showed a
/// grey face. And what is cooked dark and grey follows the colour the game gives it as it runs (`live`): a skin, and any
/// surface let be because its own art is black.
fn colour_rule(f: &Fact, row: &Row, s: &Substance, colour: V3, what: &str, v: &mut Verdict) {
    if row.set.albedo.is_some() {
        return;
    }
    let most = |c: V3| c.iter().fold(0.0f64, |a, &v| a.max(v));
    let saturation = |c: V3| if most(c) > 0.0 { (most(c) - c.iter().fold(f64::MAX, |a, &v| a.min(v))) / most(c) } else { 0.0 };
    let skin = s.family == Family::Skin;
    if skin && saturation(f.painted) - saturation(colour) > HUE_LOST {
        v.fail(what, format!("{what}: its colour is lost, a saturation of {:.2} painted and {:.2} cooked", saturation(f.painted), saturation(colour)));
    }
    let dead = most(colour) < BLACK || (skin && most(colour) < GREY_SKIN && saturation(colour) < GREY_SATURATION);
    if dead && !f.live && (skin || row.excused.contains(&8)) {
        v.fail(what, format!("{what}: cooked {:.3} {:.3} {:.3}, and it follows no colour the game gives it", colour[0], colour[1], colour[2]));
    }
}

/// C-09.
fn light_rule(f: &Fact, row: &Row, s: &Substance, finished: Option<Surface>, what: &str, v: &mut Verdict) {
    v.checked += 1;
    let tabled = || row.set.emission.unwrap_or((s.emission[0] * s.emission[1]).sqrt());
    let emission = finished.map_or_else(tabled, |d| d.emission.into_iter().fold(0.0, f32::max));
    let (shown, cast) = (luma(f.shown), luma(f.cast));
    if emission <= 0.0 {
        v.fail(what, format!("{what}: {} that gives no light", row.substance));
    } else if row.set.albedo.is_some() {
        // One colour all over: what it shows and what it casts are one number.
    } else if shown <= 1e-5 && cast <= 1e-5 {
        v.review.push(format!("{what}: dark until the game lights it"));
    } else if (cast - shown).abs() > 0.05 * shown.max(1e-5) {
        v.fail(what, format!("{what}: shows {shown:.4} and casts {cast:.4}"));
    }
}

/// What kind of light a substance's surfaces give, against a particle's: a flame beside a flame, a glow beside a glow.
fn same_light(family: Family, kind: ParticleKind) -> bool {
    match kind {
        ParticleKind::Fire => family == Family::Lava,
        ParticleKind::Spark | ParticleKind::Beam => matches!(family, Family::Star | Family::Light),
        _ => false,
    }
}

/// C-12.
fn particles(corpus: &Corpus, tables: &Tables, v: &mut Verdict) {
    // What each model's own surfaces give.
    let mut gives: BTreeMap<&str, BTreeSet<Family>> = BTreeMap::new();
    // And which draw a Star Bit: a clear gem, which lights nothing of its own and takes no lamp (12-22).
    let mut gems: BTreeSet<&str> = BTreeSet::new();
    for f in &corpus.surfaces {
        if tables.of(f).is_some_and(|r| r.0.substance == "gem") {
            gems.insert(&f.model);
        }
        if let Some((_, s)) = tables.of(f).filter(|r| shines(r.1)) {
            gives.entry(&f.model).or_default().insert(s.family);
        }
    }
    let mut starts: BTreeMap<&str, BTreeSet<String>> = BTreeMap::new();
    for s in &corpus.started {
        for p in &s.particles {
            starts.entry(p).or_default().insert(s.group.to_lowercase());
        }
    }
    let none = BTreeSet::new();
    v.checked = corpus.emitters.len();
    for e in &corpus.emitters {
        let Some(p) = tables.particles.get(e) else {
            v.fail(e, format!("{e} has no substance"));
            continue;
        };
        let Some(kind) = Particles::kind(&p.substance).filter(|_| p.light != ParticleLight::None) else { continue };
        let twice: BTreeSet<&str> = starts
            .get(e.as_str())
            .unwrap_or(&none)
            .iter()
            .map(String::as_str)
            .filter(|m| gives.get(m).is_some_and(|g| g.iter().any(|f| same_light(*f, kind))))
            .collect();
        let named: BTreeSet<&str> = p.owners.iter().map(String::as_str).collect();
        if let Some(m) = twice.difference(&named).next() {
            v.fail(e, format!("{e}: {m} gives this light already"));
        } else if let Some(m) = named.difference(&twice).find(|m| !gems.contains(**m) || gives.contains_key(**m)) {
            v.fail(e, format!("{e}: {m} does not start it, or gives no such light"));
        } else if !named.is_empty() {
            v.review.push(format!("{e}: its light is {}'s", p.owners.join(", ")));
        }
    }
    for p in tables.particles.iter().filter(|p| !corpus.emitters.contains(&p.effect)) {
        v.fail(&p.effect, format!("{}: the game has no such emitter", p.effect));
    }
}

const NAME_WORDS: [&str; 10] = ["name", "names", "stem", "model", "material", "texture", "textures", "object", "actor", "file"];
const NAME_TESTS: [&str; 10] = ["contains(", "starts_with(", "ends_with(", "strip_prefix(", "strip_suffix(", "eq_ignore_ascii_case(", "find(", "compare(", "==", "!="];
/// C's own, which take the name first and the words after it.
const C_NAME_TESTS: [&str; 6] = ["strcmp(", "strncmp(", "strstr(", "stricmp(", "strnicmp(", "strcasecmp("];

fn says_a_name(code: &str) -> bool {
    code.split(|c: char| !c.is_ascii_alphanumeric() && c != '_').any(|w| NAME_WORDS.contains(&w) || w.ends_with("_name") || w.ends_with("_stem"))
}

/// Whether a line asks a name for words: a text beside a comparison, or a list's word looked for in the name.
fn tests_a_name(bare: &str) -> bool {
    // Outside its texts: every second piece between quotes.
    let texts: Vec<&str> = bare.split('"').collect();
    let beside = texts.chunks(2).enumerate().any(|(n, pair)| {
        let before = pair[0].trim_end().trim_end_matches(['&', 'b', '[']).trim_end();
        let after = texts.get(2 * n).filter(|_| n > 0).map_or("", |t| t.trim_start());
        (pair.len() == 2 && NAME_TESTS.iter().any(|op| before.ends_with(op))) || after.starts_with("==") || after.starts_with("!=")
    });
    let called = texts.len() > 1 && C_NAME_TESTS.iter().any(|f| texts[0].contains(f));
    if (beside || called) && says_a_name(&texts.iter().step_by(2).copied().collect::<Vec<_>>().join(" ")) {
        return true;
    }
    // `name.contains(w)`, `stem.to_lowercase().ends_with(word)`: the name itself is what is searched.
    NAME_TESTS[..6].iter().any(|op| {
        bare.match_indices(op).any(|(at, _)| {
            let of = bare[..at].strip_suffix('.').unwrap_or("").trim_end_matches("()");
            let of = [".to_ascii_lowercase", ".to_lowercase", ".as_str", ".as_bytes"].iter().fold(of, |of, end| of.strip_suffix(end).unwrap_or(of));
            let word = of.rsplit(|c: char| !c.is_ascii_alphanumeric() && c != '_').next().unwrap_or("");
            !word.is_empty() && says_a_name(word) && !matches!(word, "names" | "textures")
        })
    })
}

/// C-13: how many lines of a source were read, and those that compare a model's, material's or texture's name with
/// words, by themselves or as the arms of a match on one. A test's lines are no rule; a line that cites `C-13:` and
/// its reason, or stands under one that does, is let by.
pub fn name_rules(text: &str) -> (usize, Vec<(usize, String)>) {
    let code = text.split("#[cfg(test)]").next().unwrap_or(text);
    let (mut out, mut count, mut above, mut matching) = (Vec::new(), 0, "", false);
    for (n, line) in code.lines().enumerate() {
        let bare = line.split("//").next().unwrap_or("").trim();
        let cited = line.contains("// C-13:") || above.trim_start().starts_with("// C-13:");
        above = line;
        if bare.is_empty() {
            continue;
        }
        count += 1;
        let arm = bare.starts_with('"') && bare.contains("=>");
        if (tests_a_name(bare) || (matching && arm)) && !cited {
            out.push((n + 1, bare.to_string()));
        }
        let on = bare.split_once("match ").map(|m| m.1).filter(|m| m.ends_with('{'));
        matching = on.map_or(matching && bare != "}", says_a_name);
    }
    (count, out)
}

/// What C-13 reads: every file that says what a surface is made of, in the importer and in the renderer.
pub fn sources() -> Vec<(&'static str, &'static str)> {
    vec![
        ("art_split.rs", include_str!("art_split.rs")),
        ("hit_record.rs", include_str!("hit_record.rs")),
        ("rt_census.rs", include_str!("rt_census.rs")),
        ("rt_marks.rs", include_str!("rt_marks.rs")),
        ("rt_measure.rs", include_str!("rt_measure.rs")),
        ("material_marks.rs", include_str!("material_marks.rs")),
        ("debake.rs", include_str!("debake.rs")),
        ("debake_map.rs", include_str!("debake_map.rs")),
        ("materials_table.rs", include_str!("materials_table.rs")),
        ("celestial.rs", include_str!("celestial.rs")),
        ("sky_hdr.rs", include_str!("sky_hdr.rs")),
        ("pbr_pack.rs", include_str!("pbr_pack.rs")),
        ("census_invariants.rs", include_str!("census_invariants.rs")),
        ("celestial.h", include_str!("../../../../runtime/include/galaxy/render/pbr/celestial.h")),
        ("display_transform.h", include_str!("../../../../runtime/include/galaxy/render/pbr/display_transform.h")),
        ("pbr_pak.h", include_str!("../../../../runtime/include/galaxy/render/pbr/pbr_pak.h")),
        ("shader_words.h", include_str!("../../../../runtime/include/galaxy/render/pbr/shader_words.h")),
        ("surface_closure.h", include_str!("../../../../runtime/include/galaxy/render/pbr/surface_closure.h")),
        ("surface_record.h", include_str!("../../../../runtime/include/galaxy/render/pbr/surface_record.h")),
        ("celestial.cpp", include_str!("../../../../runtime/src/render/pbr/celestial.cpp")),
        ("display_transform.cpp", include_str!("../../../../runtime/src/render/pbr/display_transform.cpp")),
        ("pbr_pak.cpp", include_str!("../../../../runtime/src/render/pbr/pbr_pak.cpp")),
        ("surface_closure.cpp", include_str!("../../../../runtime/src/render/pbr/surface_closure.cpp")),
        ("display_transform.hlsli", include_str!("../../../../runtime/shaders/pbr/display_transform.hlsli")),
        ("sky_core.hlsli", include_str!("../../../../runtime/shaders/pbr/sky_core.hlsli")),
        ("surface_closure.hlsli", include_str!("../../../../runtime/shaders/pbr/surface_closure.hlsli")),
        ("surface_record.hlsli", include_str!("../../../../runtime/shaders/pbr/surface_record.hlsli")),
    ]
}

/// The first tracer's classifiers, which the surface table stands in for: their rules by name go with them when the
/// renderers read the table, and until then the census's report counts them.
pub fn old_sources() -> Vec<(&'static str, &'static str)> {
    vec![("hit_record.rs", include_str!("hit_record.rs")), ("rt_census.rs", include_str!("rt_census.rs")), ("rt_measure.rs", include_str!("rt_measure.rs"))]
}

/// The lobe's split sum, read from the shaders' own table (runtime/shaders/rt/shade_dfg.hlsli).
fn dfg_table() -> &'static [[f32; 2]] {
    static TABLE: std::sync::OnceLock<Vec<[f32; 2]>> = std::sync::OnceLock::new();
    TABLE.get_or_init(|| {
        let text = include_str!("../../../../runtime/shaders/rt/shade_dfg.hlsli");
        let table: Vec<[f32; 2]> = text
            .split_once("kShadeDfg[1024]")
            .map_or("", |t| t.1)
            .split("float2(")
            .skip(1)
            .filter_map(|t| {
                let mut v = t.split(')').next()?.split(',').map(|v| v.trim().trim_end_matches('f').parse().ok());
                Some([v.next()??, v.next()??])
            })
            .collect();
        assert_eq!(table.len(), 1024, "shade_dfg.hlsli");
        table
    })
}

const NV_LEAST: f32 = 0.005;

fn dfg(nv: f32, rough: f32) -> [f32; 2] {
    let table = dfg_table();
    let u = ((nv.max(NV_LEAST) - NV_LEAST) / (1.0 - NV_LEAST)).clamp(0.0, 1.0).sqrt() * 31.0;
    let w = rough.clamp(0.0, 1.0) * 31.0;
    let (x, y) = ((u as usize).min(30), (w as usize).min(30));
    let (fx, fy) = (u - x as f32, w - y as f32);
    let at = |x: usize, y: usize, k: usize| table[y * 32 + x][k];
    [0, 1].map(|k| {
        let a = at(x, y, k) + (at(x + 1, y, k) - at(x, y, k)) * fx;
        let b = at(x, y + 1, k) + (at(x + 1, y + 1, k) - at(x, y + 1, k)) * fx;
        a + (b - a) * fy
    })
}

fn film(nv: f32, n: f32, d: f32) -> [f32; 3] {
    let pi = std::f32::consts::PI;
    [(610.0, 80.0), (550.0, 80.0), (465.0, 60.0)].map(|(wavelength, width): (f32, f32)| {
        let ct = (1.0 - (1.0 - nv * nv) / (n * n)).max(0.0).sqrt();
        let (rs, rp) = ((nv - n * ct) / (nv + n * ct), (n * nv - ct) / (n * nv + ct));
        let r = 0.5 * (rs * rs + rp * rp);
        let path = 2.0 * n * d * ct;
        let spread = pi * path * width / (wavelength * wavelength);
        let s2 = 0.5 - 0.5 * (2.0 * pi * path / wavelength).cos() * (-0.5 * spread * spread).exp();
        4.0 * r * s2 / ((1.0 - r) * (1.0 - r) + 4.0 * r * s2).max(1e-6)
    })
}

/// What a surface sends back, through and behind of an even white room at a look: the sum of the shares that
/// surface_closure.hlsli `pbr_look` gives its layers (pbr_tests.cpp holds this to that text by
/// surface_furnace_golden.txt). 1: nothing is lost. `floor` is a light painted on top, 0 in the game: the rule's own
/// test plants one.
pub fn furnace_sum(s: &Surface, nv: f32, thickness: f32, floor: f32) -> [f32; 3] {
    let f0_of = |n: f32| ((n - 1.0) / (n + 1.0)).powi(2);
    let nv = nv.clamp(0.0, 1.0).max(NV_LEAST);
    // A lobe of even light with its multiple scattering; `f90` is what it rises to at a flat look.
    let all = |f0: f32, f90: f32, d: [f32; 2]| {
        let e = (d[0] + d[1]).max(1e-4);
        let single = f0 * d[0] + f90 * d[1];
        let avg = f0 + (f90 - f0) / 21.0;
        single + single * avg / (1.0 - avg * (1.0 - e)) * (1.0 - e)
    };
    let share = s.coat.clamp(0.0, 1.0);
    let coat = share * all(f0_of(s.coat_ior), 1.0, dfg(nv, s.coat_roughness));
    let rise = (1.0 - nv).clamp(0.0, 1.0).powf(5.0 + (1.5 - 5.0) * s.sheen_roughness.clamp(0.0, 1.0));
    let own = dfg(nv, s.roughness);
    let dielectric = f0_of(s.ior) * (1.0 - share * 0.75);
    let edge = (nv * (1.0 - nv).powi(6) * 13.0).clamp(0.0, 1.0) * s.metalness;
    let bands = film(nv, s.ior, s.film_nm);
    let albedo = s.art.open();
    // Its fibres' and grains' own hue (pbr_hue, pbr_matt): the sheen's whole, the mirror's by how rough it is.
    let strongest = albedo.into_iter().fold(0.0f32, f32::max);
    let hue = if strongest > 1e-4 { albedo.map(|c| c / strongest) } else { [1.0; 3] };
    let matt = ((s.roughness - 0.55) / 0.3).clamp(0.0, 1.0) * (1.0 - s.metalness);  // kPbrMattFrom 0.55, kPbrMattWhole 0.85
    [0, 1, 2].map(|k| {
        let mut left = 1.0 - coat;
        let sheen = left * s.sheen[k] * hue[k] * rise;
        left -= sheen;
        let through = s.through[k];
        let f0 = dielectric + (s.f0[k] - dielectric) * s.metalness;
        let mut mirror = all(f0, 1.0 + (f0 - 1.0) * share, own) * (1.0 + (s.edge_tint[k] - 1.0) * edge);
        if s.film_nm > 0.0 {
            mirror = bands[k] + (mirror - bands[k]) * s.metalness;
        } else if s.transport == Transport::Thin {
            let rt = mirror * through;
            mirror += (1.0 - mirror) * (1.0 - mirror) * mirror * through * through / (1.0 - rt * rt).max(1e-4);
        }
        let mirror = left * mirror.clamp(0.0, 1.0) * (1.0 + (hue[k] - 1.0) * matt);
        left = (left - mirror) * (1.0 - s.metalness);
        let body = match s.transport {
            Transport::Opaque => left * albedo[k],
            // A pigmented sheet passes and sends back its own colour (surface_closure.hlsli): albedo (1 - through albedo)
            // in front, through albedo past it; a clear one (spread 0) passes what its `through` leaves.
            Transport::Thin if s.thin_spread > 0.0 => left * albedo[k] * (1.0 - through * albedo[k]) + left * through * albedo[k],
            Transport::Thin => left * (1.0 - through) * albedo[k] + left * through,
            Transport::Solid | Transport::Medium => {
                let kept = through.clamp(0.0, 1.0).powf(thickness.max(0.0) / s.depth.max(1e-3));
                left * kept + if s.transport == Transport::Medium { left * (1.0 - kept) * albedo[k] } else { 0.0 }
            }
        };
        coat + sheen + mirror + body + floor
    })
}

/// A surface with nothing in it that absorbs: every colour it keeps is white.
pub fn whitened(s: &Surface) -> Surface {
    let white = [1.0; 3];
    Surface {
        art: ArtColour::MAP,
        f0: if s.metalness > 0.0 { white } else { s.f0 },
        edge_tint: white,
        through: if s.transport == Transport::Opaque { s.through } else { white },
        ..*s
    }
}

/// The looks and thicknesses the furnace is run at.
pub const FURNACE_LOOKS: [f32; 12] = [0.005, 0.02, 0.05, 0.1, 0.17, 0.25, 0.34, 0.5, 0.64, 0.77, 0.9, 1.0];
pub const FURNACE_THICK: [f32; 5] = [0.0, 1.0, 12.0, 80.0, 800.0];

/// What is wrong with a surface in the white room.
pub fn furnace_fault(s: &Surface, floor: f32) -> Option<String> {
    let pure = whitened(s);
    for nv in FURNACE_LOOKS {
        for thick in FURNACE_THICK {
            let most = furnace_sum(s, nv, thick, floor).into_iter().fold(0.0f32, f32::max);
            if most > FURNACE[1] + 1e-4 {
                return Some(format!("sends back {most:.4} of the light at n.v {nv}, {thick} thick"));
            }
            let sum = furnace_sum(&pure, nv, thick, floor);
            let (least, most) = (sum.into_iter().fold(f32::MAX, f32::min), sum.into_iter().fold(0.0f32, f32::max));
            if least < FURNACE[0] || most > FURNACE[1] + 1e-4 {
                return Some(format!("with nothing to absorb it sends back {least:.4} to {most:.4} at n.v {nv}, {thick} thick"));
            }
        }
    }
    None
}

/// C-15: every row's surface as the record keeps it, its art at the brightest albedo allowed.
fn furnace(tables: &Tables, v: &mut Verdict) {
    let mut seen: BTreeSet<[u32; 16]> = BTreeSet::new();
    for row in tables.materials.iter() {
        let Some(s) = tables.substances.get(&row.substance).filter(|s| s.drawn) else { continue };
        let record = materials_table::SurfaceRecord::pack(&materials_table::surface(row, s, ArtColour::even([0.9; 3])));
        if !seen.insert(record.words) {
            continue;
        }
        v.checked += 1;
        if let Some(why) = furnace_fault(&record.unpack(), tables.floor) {
            v.fail(format!("{} line {}", row.substance, row.line), format!("line {} {}: {why}", row.line, row.substance));
        }
    }
}

/// C-15 over the game file's records, each once, named by the first surface that wears it.
fn finished_furnace(corpus: &Corpus, tables: &Tables, v: &mut Verdict) {
    let mut seen = BTreeSet::new();
    for f in &corpus.surfaces {
        let Some(d) = f.finished.filter(|d| seen.insert(d.record)) else { continue };
        v.checked += 1;
        if let Some(why) = furnace_fault(&d.surface, tables.floor) {
            v.fail(called(f), format!("{}: {why}", called(f)));
        }
    }
}

#[cfg(test)]
pub(super) mod tests {
    use super::super::debake::Posed;
    use super::super::debake_map::Picture;
    use super::super::model_ir::{ChannelIr, CoordIr, CoordMatrixIr, MaterialIr, ModelIr, ShapeIr, StageIr};
    use super::super::model_write::{MeshStreams, MESH_COLOR0, MESH_NORMAL};
    use super::super::art_split::{Fetch, Node};
    use super::*;

    const NONE: u32 = 0xFFFF_FFFF;

    /// A thing of the small game the rules are tried on: a ball with one map and one painted light, and its row.
    #[derive(Clone)]
    pub(in crate::cook) struct Asset {
        pub(in crate::cook) model: &'static str,
        /// The map's two colours, in checks (sRGB bytes).
        pub(in crate::cook) map: [[u8; 3]; 2],
        /// What is painted on the vertices, by the normal (as stored, 0 to 1).
        pub(in crate::cook) paint: fn(V3) -> f64,
        /// Its map is read by the view and not by the mesh: a painted reflection and nothing else.
        pub(in crate::cook) seen: bool,
        /// Substance, settings, reason; no substance: no row.
        pub(in crate::cook) row: (&'static str, &'static str, &'static str),
        /// The row is for this model alone.
        pub(in crate::cook) only: bool,
    }

    fn even(_: V3) -> f64 {
        0.8
    }
    /// A light from above over an even shade, as the game's painters did it.
    fn from_above(n: V3) -> f64 {
        0.45 + 0.4 * n[1].max(0.0)
    }
    /// The same past what four stops can mend.
    fn black_below(n: V3) -> f64 {
        if n[1] > 0.0 { 1.0 } else { 0.004 }
    }

    pub(in crate::cook) const fn asset(model: &'static str, map: [[u8; 3]; 2], paint: fn(V3) -> f64, substance: &'static str, set: &'static str) -> Asset {
        Asset { model, map, paint, seen: false, row: (substance, set, ""), only: false }
    }

    /// A hill and its coarse copy, a leaf, a window, a pipe, a lamp with a dark half and a lava rock.
    fn game() -> Vec<Asset> {
        vec![
            asset("hill", [[120, 110, 90], [130, 120, 100]], from_above, "rock", ""),
            asset("hilllow", [[122, 110, 90], [128, 120, 100]], from_above, "rock", ""),
            asset("bush", [[60, 120, 40], [70, 130, 50]], from_above, "leaf", ""),
            asset("window", [[200, 220, 230], [210, 230, 240]], even, "glass-pane", ""),
            asset("pipe", [[180, 180, 180], [190, 190, 190]], even, "steel", ""),
            asset("lantern", [[255, 230, 160], [20, 16, 10]], even, "lamp", ""),
            asset("ember", [[255, 120, 20], [90, 20, 5]], even, "lava", ""),
        ]
    }

    /// The ball unwrapped over one tile, its stage the map times the vertex colour.
    pub(in crate::cook) fn ball(a: &Asset) -> (ModelIr, Vec<Option<Picture>>, MeshStreams, Posed) {
        let (rings, around) = (24usize, 48usize);
        let mut s = MeshStreams { attributes: MESH_NORMAL | MESH_COLOR0, coordinates: vec![true], ..Default::default() };
        let mut posed = Posed { positions: Vec::new(), normals: Vec::new(), indices: Vec::new() };
        for i in 0..=rings {
            for j in 0..=around {
                let (v, u) = (i as f64 / rings as f64, j as f64 / around as f64);
                let (t, p) = (std::f64::consts::PI * v, std::f64::consts::TAU * u);
                let n = [t.sin() * p.cos(), t.cos(), t.sin() * p.sin()];
                posed.normals.push(n);
                posed.positions.push(n.map(|x| 100.0 * x));
                s.normals.push(n.map(|x| x as f32));
                s.positions.push(n.map(|x| 100.0 * x as f32));
                s.coords.push([u as f32, v as f32]);
                let c = ((a.paint)(n) * 255.0).round() as u32;
                s.colors.push(c << 24 | c << 16 | c << 8 | 255);
                if i < rings && j < around {
                    let (row, k) = (around as u32 + 1, (i * (around + 1) + j) as u32);
                    s.indices.extend([k, k + 1, k + row, k + 1, k + row + 1, k + row]);
                }
            }
        }
        posed.indices = s.indices.clone();
        s.base_vertices = s.positions.len() as u32;
        let stage = StageIr {
            map: 0,
            coord: 0,
            channel: 4,
            color_in: if a.seen { [15, 15, 15, 8] } else { [15, 8, 10, 15] },
            color_clamp: 1,
            alpha_in: [7, 7, 7, 5],
            alpha_clamp: 1,
            color_constant: 0x0C,
            alpha_constant: 0x1C,
            ..Default::default()
        };
        let material = MaterialIr {
            name: "Skin".into(),
            pixel_stage_count: 1,
            stages: vec![stage],
            channel_count: 1,
            channels: [ChannelIr { material_source: 1, ..Default::default() }, ChannelIr::default(), ChannelIr::default(), ChannelIr::default()],
            material_color: [[255; 4]; 2],
            registers: [[255; 4]; 4],
            constants: [[255; 4]; 4],
            coords: vec![if a.seen { CoordIr { kind: 1, source: 1, matrix: 0 } } else { CoordIr { kind: 1, source: 4, matrix: NONE } }],
            matrices: vec![CoordMatrixIr { slot: 0, projection: 0, info: 7, center: [0.0; 3], scale: [1.0; 2], rotation: 0.0, translation: [0.0; 2], effect: [[0.0; 4]; 4] }],
            textures: vec![0],
            swaps: [[0, 1, 2, 3]; 4],
            alpha_comp0: 7,
            alpha_comp1: 7,
            ..Default::default()
        };
        let mut texture = model_ir::plain_texture("map".into(), 16, 16, 0);
        (texture.wrap_s, texture.wrap_t) = (1, 1);
        let shape = ShapeIr { groups: Vec::new(), material: 0, matrix_type: 0, radius: 0.0, min: [0.0; 3], max: [0.0; 3] };
        let ir = ModelIr { materials: vec![material], textures: vec![texture], shapes: vec![shape], ..Default::default() };
        let texels = (0..256).map(|n| a.map[(n % 16 / 4 + n / 16 / 4) % 2]).map(|[r, g, b]| [r, g, b, 255]).collect();
        (ir, vec![Some(Picture::new(16, 16, texels))], s, posed)
    }

    /// The small game read by its tables, as `corpus` reads the disc.
    fn read(assets: &[Asset]) -> (Corpus, Tables) {
        let balls: Vec<_> = assets.iter().map(ball).collect();
        let laid: Vec<Laid> = balls.into_iter().map(|(ir, pictures, mesh, posed)| Laid { ir: Box::leak(Box::new(ir)), pictures, meshes: vec![mesh], posed: vec![posed] }).collect();
        let mut tables = shipped().unwrap();
        let mut rows = Vec::new();
        for (n, (a, l)) in assets.iter().zip(&laid).enumerate() {
            let m = &l.ir.materials[0];
            let signature = l.signature(m, &art_split::split(m).unwrap()).0;
            let (substance, set, reason) = a.row;
            if !substance.is_empty() {
                // A row for one model must say why (Materials::parse); one made here may leave it out.
                let text = format!("signature\tonly\tsubstance\tset\tstate\treason\tseen on\n{signature:016x}\t\t{substance}\t{set}\tverified\t{reason}\t{}\n", a.model);
                let mut row = Materials::parse(&text, &tables.substances).unwrap().iter().next().unwrap().clone();
                row.only = if a.only { a.model.to_string() } else { String::new() };
                row.line = n + 2;
                rows.push(row);
            }
        }
        tables.materials = Materials::from_rows(rows);
        tables.particles = Particles::parse("effect\tsubstance\tlight\temission\towner\tnote\nEmberFire00\tfire\town\t500\tember\nHillDust00\tdust\t\t0\n").unwrap();
        tables.celestial = celestial::parse(
            "stage\trow\ttoward\tradius\tlight\tof\tturn\texposure\tsky\tnote\nOneGalaxy\tstage\t\t\t\torbit\t\t60 120\nOneGalaxy\tsun\t0 1 0\t1\t314 300 280\n",
        )
        .unwrap();
        let mut corpus = Corpus::default();
        for (a, l) in assets.iter().zip(&laid) {
            corpus.surfaces.extend(laid_facts(a.model, l, &tables, &Written::default()));
        }
        corpus.stages = BTreeSet::from(["OneGalaxy".to_string()]);
        corpus.emitters = BTreeSet::from(["EmberFire00".to_string(), "HillDust00".to_string()]);
        let started = |group: &str, p: &str| Started { group: group.into(), unique: "x".into(), particles: vec![p.into()] };
        corpus.started = vec![started("Ember", "EmberFire00"), started("Hill", "HillDust00")];
        (corpus, tables)
    }

    const CLEAN: &str = "fn class(record: &Record) -> Class {\n    record.class\n}\n";

    /// The one rule that refuses, and what it says. The cook stops on it, and no other rule has a word to say: the
    /// fault is that rule's alone to find.
    fn refused(corpus: &Corpus, tables: &Tables, source: &str) -> (&'static str, String) {
        let verdicts = judge(corpus, tables, &[("made_of.rs", source)]);
        assert_eq!(verdicts.len(), 15);
        let failed: Vec<&Verdict> = verdicts.iter().filter(|v| !v.failures.is_empty()).collect();
        assert_eq!(failed.len(), 1, "{:?}", failed.iter().map(|v| (v.id, &v.failures)).collect::<Vec<_>>());
        assert!(gate(&verdicts).unwrap_err().to_string().contains(failed[0].id));
        (failed[0].id, failed[0].failures.join("; "))
    }

    /// A planted fault: the rule `id` and no other refuses it, and says `words`.
    fn plant(id: &str, words: &str, assets: &[Asset], then: &dyn Fn(&mut Corpus, &mut Tables)) {
        let (mut corpus, mut tables) = read(assets);
        then(&mut corpus, &mut tables);
        let (by, said) = refused(&corpus, &tables, CLEAN);
        assert_eq!(by, id, "{said}");
        assert!(said.contains(words), "{said}");
    }

    #[test]
    fn the_small_game_passes_all_fifteen() {
        let (corpus, tables) = read(&game());
        let verdicts = judge(&corpus, &tables, &[("made_of.rs", CLEAN)]);
        gate(&verdicts).unwrap();
        assert!(verdicts.iter().all(|v| v.checked > 0), "each has something to look at: {:?}", verdicts.iter().map(|v| (v.id, v.checked)).collect::<Vec<_>>());
        let hill = &corpus.surfaces[0];
        assert!(hill.before > 0.5 && hill.after < 0.1 && hill.how == How::Vertex(Cleaned::Clean), "{hill:?}");
        let lantern = corpus.surfaces.iter().find(|f| f.model == "lantern").unwrap();
        assert!(luma(lantern.shown) > 0.1 && (luma(lantern.cast) / luma(lantern.shown) - 1.0).abs() < 0.02, "{lantern:?}");
    }

    #[test]
    fn c01_a_signature_with_no_row_is_refused() {
        let mut assets = game();
        assets.push(asset("crate", [[90, 60, 30], [100, 70, 40]], even, "", ""));
        plant("C-01", "crate/Skin has no row", &assets, &|_, _| {});
        // Nor is a row nobody has looked at enough, or one for nothing on the disc.
        plant("C-01", "hill/Skin is only proposed", &game(), &|_, t| {
            let mut rows: Vec<Row> = t.materials.iter().cloned().collect();
            rows[0].state = State::Proposed;
            t.materials = Materials::from_rows(rows);
        });
        plant("C-01", "is on no surface", &game(), &|_, t| {
            let mut rows: Vec<Row> = t.materials.iter().cloned().collect();
            rows.push(Row { signature: 1, ..rows[0].clone() });
            t.materials = Materials::from_rows(rows);
        });
    }

    #[test]
    fn c02_one_signature_as_two_surfaces_is_refused() {
        let mut assets = game();
        let twin = Asset { model: "boulder", only: true, row: ("wood", "", ""), ..assets[0].clone() };
        assets.push(twin.clone());
        plant("C-02", "boulder/Skin gives no reason", &assets, &|_, _| {});
        // With the reason it is let by, and listed.
        assets.pop();
        assets.push(Asset { row: ("wood", "", "a stump under the rock's map"), ..twin });
        let (corpus, tables) = read(&assets);
        let verdicts = judge(&corpus, &tables, &[("made_of.rs", CLEAN)]);
        gate(&verdicts).unwrap();
        assert!(verdicts[1].review[0].contains("a stump"));
    }

    #[test]
    fn c03_a_coarse_copy_of_another_substance_is_refused() {
        let mut assets = game();
        assets[1].row.0 = "wood";
        plant("C-03", "hilllow/Skin is wood, hill/Skin is rock", &assets, &|_, _| {});
        assets[1].row.2 = "C-03: the coarse one is a stump";
        let (corpus, tables) = read(&assets);
        gate(&judge(&corpus, &tables, &[("made_of.rs", CLEAN)])).unwrap();
    }

    #[test]
    fn c04_a_painted_reflection_left_in_the_art_is_refused() {
        let (corpus, _) = read(&game());
        assert!(corpus.surfaces.iter().all(|f| f.view == 0));
        // The pipe with a reflection painted on: the split takes it out. One put back into its art is found.
        let (ir, ..) = ball(&Asset { seen: true, ..game()[4].clone() });
        let mut split = art_split::split(&ir.materials[0]).unwrap();
        assert_eq!((split.reachable_view(), split.seen.len()), (0, 4));
        let fetch: Fetch = *split.seen.iter().next().unwrap();
        split.art[0] = split.full.put(Node::Map(fetch));
        let left = split.reachable_view();
        assert_eq!(left, 1);
        plant("C-04", "pipe/Skin: 1 looks by the view", &game(), &|c, _| c.surfaces[4].view = left);
        let mut assets = game();
        assets[2].row.0 = "";
        plant("C-04", "bush/Skin could not be split", &assets, &|c, _| c.surfaces[2].unsplit = Some("seventeen stages".into()));
    }

    #[test]
    fn c05_light_left_in_the_paint_is_refused() {
        let mut assets = game();
        assets[0].paint = black_below;
        assets[1].paint = black_below;
        plant("C-05", "hill/Skin: 0.", &assets, &|c, _| assert_eq!(c.surfaces[0].how, How::Vertex(Cleaned::Left), "{:?}", c.surfaces[0]));
    }

    #[test]
    fn c06_a_leaf_as_metal_is_refused() {
        let mut assets = game();
        assets[2].row.1 = "f0=art";
        plant("C-06", "bush/Skin: leaf, of family Leaf, as glass or metal", &assets, &|_, _| {});
        // The Bee Mario wing's old fault: glass that is a solid body.
        let text = include_str!("../../data/substances.tsv").replace("\nleaf\tleaf\t", "\nleaf\tglass\t").replace("\nglass\tglass\t", "\nglass\tmembrane\t");
        let mut assets = game();
        assets[3].row.0 = "glass";
        plant("C-06", "window/Skin: glass, of family Membrane", &assets, &|_, t| t.substances = Substances::parse(&text).unwrap());
    }

    #[test]
    fn c07_a_dielectric_that_mirrors_like_a_metal_is_refused() {
        let line = include_str!("../../data/substances.tsv").lines().find(|l| l.starts_with("rock\t")).unwrap();
        for (ior, says) in [("1.9", "0.0963"), ("1.0", "0.0000")] {
            let text = include_str!("../../data/substances.tsv").replace(line, &line.replace("\t1.5\t", &format!("\t{ior}\t")));
            plant("C-07", says, &game(), &|_, t| t.substances = Substances::parse(&text).unwrap());
        }
    }

    #[test]
    fn c07_a_metal_that_reflects_its_dark_paint_is_refused() {
        // Row 398: a metal that takes its colour from the paint is held to a metal's reflectance like any other.
        let mut assets = game();
        assets[4] = asset("pipe", [[90, 90, 90], [96, 96, 96]], even, "steel", "f0=art");
        let (corpus, tables) = read(&assets);
        let (id, said) = refused(&corpus, &tables, CLEAN);
        assert_eq!(id, "C-07", "{said}");
        assert!(said.contains("takes its reflectance from its paint"), "{said}");
        // The same metal painted light passes: it is the paint that is refused.
        assets[4] = asset("pipe", [[245, 245, 245], [250, 250, 250]], even, "steel", "f0=art");
        let (corpus, tables) = read(&assets);
        gate(&judge(&corpus, &tables, &[("made_of.rs", CLEAN)])).unwrap();
    }

    #[test]
    fn c08_black_paint_with_no_reason_is_refused() {
        let mut assets = game();
        assets[2].map = [[0; 3]; 2];
        plant("C-08", "bush/Skin: black on the disc", &assets, &|_, _| {});
        assets[2].row.2 = "C-08: the game sets its colour as it runs";
        let (mut corpus, tables) = read(&assets);
        corpus.surfaces[2].live = true;
        gate(&judge(&corpus, &tables, &[("made_of.rs", CLEAN)])).unwrap();
        // A colour given by hand is held to the same.
        let mut assets = game();
        assets[2].row.1 = "albedo=0.97,0.97,0.97";
        plant("C-08", "a mean albedo of 0.9700", &assets, &|_, _| {});
    }

    #[test]
    fn c08_a_grey_face_is_refused() {
        // The face of MarioFace as the disc has it, dark and grey, with no colour of the game's to follow.
        let face = |map, set| {
            let mut assets = game();
            assets.push(asset("face", map, even, "skin", set));
            assets
        };
        const GREY: [[u8; 3]; 2] = [[96, 96, 96], [106, 106, 106]];
        const WARM: [[u8; 3]; 2] = [[220, 150, 125], [230, 160, 130]];
        plant("C-08", "face/Skin: cooked", &face(GREY, ""), &|_, _| {});
        // A reason does not excuse it; a colour the game gives, or one by hand, does.
        let mut excused = face(GREY, "");
        excused[7].row.2 = "C-08: the game sets its colour as it runs";
        plant("C-08", "it follows no colour the game gives it", &excused, &|_, _| {});
        for (assets, live) in [(face(GREY, ""), true), (face(GREY, "albedo=0.8,0.34,0.22"), false), (face(WARM, ""), false)] {
            let (mut corpus, tables) = read(&assets);
            corpus.surfaces[7].live = live;
            gate(&judge(&corpus, &tables, &[("made_of.rs", CLEAN)])).unwrap();
        }
        // Mario's eyelids as the clamp a channel at a time cooked them, from what the disc paints.
        plant("C-08", "its colour is lost", &face(WARM, ""), &|c, _| {
            (c.surfaces[7].painted, c.surfaces[7].albedo) = ([0.70, 0.45, 0.38], [0.80, 0.78, 0.60]);
        });
        // Black art let be because the game colours it, and nothing that takes the game's colour.
        let mut assets = game();
        assets[2].map = [[0; 3]; 2];
        assets[2].row.2 = "C-08: the game sets its colour as it runs";
        plant("C-08", "bush/Skin: cooked", &assets, &|c, _| c.surfaces[2].live = false);
    }

    #[test]
    fn c09_a_lamp_that_lights_by_another_number_is_refused() {
        // Its whole face at its brightest, as a light made by hand would have it, where half is dark.
        plant("C-09", "lantern/Skin: shows", &game(), &|c, _| c.surfaces[5].cast = c.surfaces[5].cast.map(|v| 2.0 * v));
        plant("C-09", "ember/Skin: shows", &game(), &|c, _| c.surfaces[6].cast = [0.0; 3]);
    }

    #[test]
    fn c10_a_reflection_with_nothing_of_its_own_is_refused() {
        let mut assets = game();
        assets[5].seen = true;
        plant("C-10", "lantern/Skin: lamp with nothing of its own to show", &assets, &|c, _| assert!(c.surfaces[5].review.contains(&Review::OnlyView)));
        assets[5].row.1 = "albedo=0.9,0.8,0.6";
        let (corpus, tables) = read(&assets);
        gate(&judge(&corpus, &tables, &[("made_of.rs", CLEAN)])).unwrap();
    }

    #[test]
    fn c11_smooth_dry_ground_is_refused() {
        let mut assets = game();
        assets[0].row.1 = "rough=0.1";
        plant("C-11", "hill/Skin: rock at roughness 0.10, dry and bare", &assets, &|_, _| {});
        assets[0].row.1 = "rough=0.1 coat=0.6";
        let (corpus, tables) = read(&assets);
        gate(&judge(&corpus, &tables, &[("made_of.rs", CLEAN)])).unwrap();
        // Grass, snow, sand and their kin are matt, with no coat and no excuse.
        assert!(SOFT.iter().all(|s| tables.substances.get(s).is_some()), "every name of SOFT is a substance");
        for (substance, set, said) in [("snow", "rough=0.5", "snow at roughness 0.50"), ("sand", "coat=0.4", "coat 0.40, and it must be matt"), ("earth", "rough=0.6", "earth at roughness 0.60")] {
            // The hill and its far twin alike (C-03).
            assets.iter_mut().filter(|a| a.model.starts_with("hill")).for_each(|a| a.row = (substance, set, "C-11: a reason that does not excuse it"));
            plant("C-11", said, &assets, &|_, _| {});
        }
    }

    #[test]
    fn c12_an_emitter_with_no_substance_or_a_light_twice_is_refused() {
        let with = |rows: &str| Particles::parse(&format!("effect\tsubstance\tlight\temission\towner\tnote\n{rows}")).unwrap();
        plant("C-12", "Spark00 has no substance", &game(), &|c, _| {
            c.emitters.insert("Spark00".into());
        });
        // The ember's own surface gives the fire's light: its flame may not give it again.
        plant("C-12", "EmberFire00: ember gives this light already", &game(), &|_, t| {
            t.particles = with("EmberFire00\tfire\town\t500\nHillDust00\tdust\t\t0\n");
        });
        plant("C-12", "EmberFire00: hill does not start it", &game(), &|_, t| {
            t.particles = with("EmberFire00\tfire\town\t500\tember hill\nHillDust00\tdust\t\t0\n");
        });
        // A Star Bit's owner is a gem: it lights nothing of its own, and that is no fault. Any other owner that gives no light is one.
        let mut assets = game();
        assets[4] = asset("pipe", [[90, 90, 90], [96, 96, 96]], even, "gem", "");
        let (corpus, mut tables) = read(&assets);
        tables.particles = with("EmberFire00\tfire\town\t500\tember pipe\nHillDust00\tdust\t\t0\n");
        let said = judge(&corpus, &tables, &[("made_of.rs", CLEAN)]);
        let failures = &said.iter().find(|v| v.id == "C-12").unwrap().failures;
        assert!(failures.is_empty(), "{failures:?}");
        plant("C-12", "the game has no such emitter", &game(), &|_, t| {
            t.particles = with("EmberFire00\tfire\town\t500\tember\nHillDust00\tdust\t\t0\nOld00\tdust\t\t0\n");
        });
    }

    #[test]
    fn c13_a_rule_that_reads_a_name_is_refused() {
        let (corpus, tables) = read(&game());
        for line in [
            "    if material.name.contains(\"leaf\") { return Class::Leaf; }",
            "    let wet = stem.starts_with(\"ocean\") || rough < 0.2;",
            "    if &model == \"pipe\" { 1.0 } else { 0.0 }",
            "    \"Wing_v\" == texture_name",
            "    if (std::strcmp(material.name, \"IceMat\") == 0) { return kIce; }",
            "    const bool lava = std::strstr(model_name, \"Lava\") != nullptr;",
            "    if (name.compare(\"Moss\") == 0) {",
            "    WEATHERED.iter().any(|w| name.to_ascii_lowercase().contains(w))",
        ] {
            let (by, said) = refused(&corpus, &tables, &format!("fn class() {{\n{line}\n}}\n"));
            assert_eq!(by, "C-13");
            assert!(said.starts_with("made_of.rs:2: "), "{said}");
        }
        let arms = "match material.name.as_str() {\n    \"IceMat\" => Class::Ice,\n    _ => Class::Rock,\n}\nmatch key {\n    \"rough\" => 1,\n}\n";
        assert_eq!(name_rules(arms).1, vec![(2, "\"IceMat\" => Class::Ice,".to_string())]);
        // A cited file convention and a test's own names are no rule; nor is a comparison of something else.
        let fine = "// C-13: the game's own ending.\nif model.ends_with(\"low\") {}\nif key == \"rough\" {}\n#[cfg(test)]\nmod tests { if name == \"x\" {} }\n";
        assert_eq!(name_rules(fine), (2, vec![]));
        // This file's own sources pass.
        for (file, text) in sources() {
            assert_eq!(name_rules(text).1, vec![], "{file}");
        }
    }

    #[test]
    fn c14_a_stage_with_no_sky_record_is_refused() {
        plant("C-14", "TwoGalaxy: no celestial record", &game(), &|c, _| {
            c.stages.insert("TwoGalaxy".into());
        });
    }

    /// The sums the C++ closure is held to: each substance, as it is and with nothing that absorbs, at four looks.
    fn golden_sums() -> String {
        let tables = shipped().unwrap();
        let mut out = String::from(
            "# What a substance sends back, through and behind of an even white room: its name, 0 as it is or 1 with nothing that absorbs,\n# n.v, its thickness, red, green, blue. census_invariants.rs furnace_sum and surface_closure.hlsli pbr_look both make these.\n",
        );
        for s in tables.substances.iter().filter(|s| s.drawn) {
            let own = materials_table::SurfaceRecord::pack(&Surface { art: ArtColour::even([0.9; 3]), emission: [0.0; 3], ..s.surface }).unpack();
            for (white, surface) in [(0, own), (1, whitened(&own))] {
                for (nv, thick) in [(0.02, 0.0), (0.17, 12.0), (0.5, 80.0), (1.0, 800.0)] {
                    let [r, g, b] = furnace_sum(&surface, nv, thick, 0.0);
                    out.push_str(&format!("{}\t{white}\t{nv}\t{thick}\t{r:.5}\t{g:.5}\t{b:.5}\n", s.name));
                }
            }
        }
        out
    }

    #[test]
    fn the_furnaces_sums_are_the_golden_file_s() {
        assert_eq!(golden_sums(), include_str!("../../../../runtime/src/render/pbr/surface_furnace_golden.txt").replace('\r', ""));
    }

    /// Writes surface_furnace_golden.txt anew after a substance or the closure is changed on purpose.
    #[test]
    #[ignore = "writes surface_furnace_golden.txt"]
    fn write_the_golden_sums() {
        std::fs::write(concat!(env!("CARGO_MANIFEST_DIR"), "/../../runtime/src/render/pbr/surface_furnace_golden.txt"), golden_sums()).unwrap();
    }

    #[test]
    fn c15_a_light_painted_on_top_is_refused() {
        // The old picture's floor: a twentieth of white added whatever the surface is.
        plant("C-15", "of the light at n.v", &game(), &|_, t| t.floor = 0.05);
        // And the shares alone: every substance as it is, and with nothing to absorb.
        let tables = shipped().unwrap();
        for s in tables.substances.iter().filter(|s| s.drawn) {
            let surface = Surface { art: ArtColour::even([0.9; 3]), ..s.surface };
            assert_eq!(furnace_fault(&surface, 0.0), None, "{}", s.name);
            assert!(furnace_fault(&surface, 0.05).is_some(), "{}", s.name);
        }
    }
}
