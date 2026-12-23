//! The tables of surfaces, lamps, water and skies a layer's `merge/NebulaData/` may hold: the one reader of them, for the
//! validator (L311 to L318) and for the import's cook, so a table that passes the check reads in the cook.
//!
//! Four are of this Nebula: Materials, Glow, Water and Celestial. Five are of Nebula 2.0's earlier ray tracing
//! (`Rt*.tsv`): they stay valid, `converted` gives their rows in the new tables' form, and each of their columns is said
//! to be converted or no longer used (L316).
//!
//! All are text: cells apart by tabs, `#` and empty lines skipped, a row may be shorter than the header. A column's name
//! is read in any case, `_` as a space. Nothing is guessed and nothing is clamped: what does not read is a fault with its
//! line, its column and what would read.

use std::collections::{BTreeMap, BTreeSet};

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Kind {
    /// What a surface is made of.
    Materials,
    /// A surface that lights what is about it.
    Glow,
    /// How a stage's body of water looks; its shape is the body's own.
    Water,
    /// A stage's sun, moon and planets, or a room's windows.
    Celestial,
    OldMaterials,
    OldGlow,
    OldWater,
    OldStages,
    OldEffects,
}

/// Each table's place in a layer's `merge/`, in the game's own case.
pub const PATHS: [(&str, Kind); 9] = [
    ("NebulaData/Materials.tsv", Kind::Materials),
    ("NebulaData/Glow.tsv", Kind::Glow),
    ("NebulaData/Water.tsv", Kind::Water),
    ("NebulaData/Celestial.tsv", Kind::Celestial),
    ("NebulaData/RtMaterials.tsv", Kind::OldMaterials),
    ("NebulaData/RtGlow.tsv", Kind::OldGlow),
    ("NebulaData/RtWater.tsv", Kind::OldWater),
    ("NebulaData/RtStages.tsv", Kind::OldStages),
    ("NebulaData/RtEffects.tsv", Kind::OldEffects),
];

/// The table a `merge/` path is, in any case.
pub fn kind_of(path: &str) -> Option<Kind> {
    let path = path.trim_start_matches('/');
    PATHS.iter().find(|(p, _)| p.eq_ignore_ascii_case(path)).map(|(_, kind)| *kind)
}

/// What a cell may hold.
#[derive(Clone, Copy)]
enum Form {
    Text,
    /// As many numbers, one space or more between, each from the first to the last.
    Numbers(usize, f32, f32),
    /// One of these words, in any case.
    Words(&'static [&'static str]),
    /// One of these words, or the numbers.
    Either(&'static [&'static str], usize, f32, f32),
}

/// What an old column has become.
#[derive(Clone, Copy)]
enum Now {
    Here,
    Becomes(&'static str),
    Gone,
}

struct Column {
    name: &'static str,
    form: Form,
    now: Now,
}

const fn here(name: &'static str, form: Form) -> Column {
    Column { name, form, now: Now::Here }
}
const fn becomes(name: &'static str, form: Form, what: &'static str) -> Column {
    Column { name, form, now: Now::Becomes(what) }
}
const fn gone(name: &'static str, form: Form) -> Column {
    Column { name, form, now: Now::Gone }
}

const ANY: Form = Form::Numbers(1, f32::MIN, f32::MAX);
const SHARE: Form = Form::Numbers(1, 0.0, 1.0);
/// The most light a surface's record can say, cd/m2.
pub const EMISSION_MOST: f32 = 65408.0;

const MATERIALS: [Column; 7] = [
    here("signature", Form::Text),
    here("only", Form::Text),
    here("substance", Form::Text),
    here("set", Form::Text),
    here("state", Form::Words(&["proposed", "verified"])),
    here("reason", Form::Text),
    here("seen on", Form::Text),
];
const GLOW: [Column; 5] = [
    here("only", Form::Text),
    here("colour", Form::Either(&["own"], 3, 0.0, f32::MAX)),
    here("candela", Form::Numbers(1, 0.0, f32::MAX)),
    here("spot", Form::Numbers(2, 0.0, 90.0)),
    here("note", Form::Text),
];
const WATER: [Column; 6] = [
    here("stage", Form::Text),
    here("body", Form::Text),
    here("fluid", Form::Text),
    here("medium", Form::Words(&["sea", "pool", "spring", "river", "globe"])),
    here("waves", SHARE),
    here("note", Form::Text),
];
const CELESTIAL: [Column; 11] = [
    here("stage", Form::Text),
    here("row", Form::Words(&["stage", "interior", "sun", "moon", "lava-sun", "planet-shine", "galaxy-core", "sky-sun", "portal", "phase"])),
    here("toward", Form::Text),
    here("radius", Form::Numbers(1, 0.0, 89.0)),
    here("light", Form::Numbers(3, 0.0, f32::MAX)),
    here("of", Form::Text),
    here("turn", Form::Numbers(3, f32::MIN, f32::MAX)),
    here("exposure", Form::Numbers(2, 1.0, 10000.0)),
    here("sky", Form::Numbers(1, 0.0, 10000.0)),
    here("lighting", Form::Numbers(1, 0.0, 10000.0)),
    here("note", Form::Text),
];
const OLD_MATERIALS: [Column; 17] = [
    becomes("model", Form::Text, "only"),
    becomes("material", Form::Text, "only"),
    becomes("class", Form::Words(&["dielectric", "gloss", "metal", "glass", "cutout", "ramp", "emissive", "painted", "translucent", "water", "water_foam"]), "substance"),
    becomes("roughness", ANY, "set rough="),
    gone("metal", ANY),
    gone("ior", ANY),
    becomes("thickness", ANY, "set depth="),
    gone("tint keep", ANY),
    gone("body", ANY),
    gone("shine", ANY),
    gone("emission", Form::Numbers(3, f32::MIN, f32::MAX)),
    becomes("note", Form::Text, "reason"),
    gone("traced", Form::Words(&["hidden", "lens", "raster", "hot"])),
    becomes("kind", Form::Words(&["art", "program", "sprite", "gold", "silver", "copper", "iron", "chrome", "brass", "platinum"]), "substance"),
    gone("through", ANY),
    gone("debake", Form::Either(&["auto"], 1, 0.0, 1.0)),
    gone("colour", Form::Numbers(3, 0.0, 1.0)),
];
/// RtGlow.tsv has no header: its cells stand in this order.
const OLD_GLOW: [Column; 4] = [
    becomes("model", Form::Text, "only"),
    becomes("colour", Form::Either(&["own"], 3, 0.0, f32::MAX), "colour"),
    becomes("candela", ANY, "candela"),
    becomes("spot", Form::Numbers(2, 0.0, 90.0), "spot"),
];
const OLD_WATER: [Column; 4] = [
    becomes("model", Form::Text, "body"),
    becomes("material", Form::Text, "body"),
    gone("twin backface", Form::Words(&["0", "1"])),
    becomes("wave scale", SHARE, "waves"),
];
const OLD_STAGES: [Column; 17] = [
    becomes("stage", Form::Text, "stage"),
    gone("sun", Form::Text),
    gone("sun gain", Form::Numbers(1, 0.0, 4.0)),
    gone("sun size", Form::Numbers(1, 0.0, 0.2)),
    gone("ambient gain", Form::Numbers(1, 0.0, 4.0)),
    gone("sky gain", Form::Numbers(1, 0.0, 4.0)),
    becomes("exposure low", Form::Numbers(1, 1.0, 10000.0), "exposure"),
    becomes("exposure high", Form::Numbers(1, 1.0, 10000.0), "exposure"),
    gone("air", Form::Numbers(1, 0.0, 0.01)),
    gone("air colour", Form::Numbers(3, 0.0, 1.0)),
    gone("water clear", Form::Numbers(1, 1.0, 100_000.0)),
    gone("wave scale", Form::Numbers(1, 0.01, 1.0)),
    gone("shadow sets", Form::Words(&["keep"])),
    becomes("note", Form::Text, "note"),
    gone("water hue", SHARE),
    gone("sky hue", SHARE),
    gone("water", Form::Words(&["sea", "lagoon", "fresh", "cave", "still"])),
];
const OLD_EFFECTS: [Column; 6] = [
    becomes("effect", Form::Text, "effect"),
    becomes(
        "class",
        Form::Words(&[
            "beam or laser", "cannon flash", "cutscene effect", "dark or shadow", "debris, shard or leaf", "electricity", "explosion or fuse",
            "fire or lava", "glow or lamp", "ice or crystal sparkle", "impact flash", "launch or pull star", "luma or magic",
            "mark, emote or screen", "motion streak", "not added to the picture", "pick-up glow", "signal or energy", "smoke, steam or dust",
            "spin of the player", "star sparkle", "warp or appearance", "water",
        ]),
        "substance",
    ),
    gone("luminance", Form::Numbers(1, 0.0, 100_000.0)),
    gone("behaviour", Form::Words(&["steady", "flicker", "pulse", "flash", "streak", "own"])),
    gone("shape", Form::Words(&["bubble", "film", "flat", "drop", "spray", "veil", "fizz"])),
    gone("owner", Form::Text),
];

impl Kind {
    fn columns(self) -> &'static [Column] {
        match self {
            Kind::Materials => &MATERIALS,
            Kind::Glow => &GLOW,
            Kind::Water => &WATER,
            Kind::Celestial => &CELESTIAL,
            Kind::OldMaterials => &OLD_MATERIALS,
            Kind::OldGlow => &OLD_GLOW,
            Kind::OldWater => &OLD_WATER,
            Kind::OldStages => &OLD_STAGES,
            Kind::OldEffects => &OLD_EFFECTS,
        }
    }
    /// The columns a table must have.
    fn needed(self) -> &'static [&'static str] {
        match self {
            Kind::Materials => &["only", "substance"],
            Kind::Glow => &["only", "colour", "candela"],
            Kind::Water => &["stage", "body"],
            Kind::Celestial => &["stage", "row"],
            Kind::OldMaterials | Kind::OldWater => &["model", "material"],
            Kind::OldGlow => &[],
            Kind::OldStages => &["stage"],
            Kind::OldEffects => &["effect"],
        }
    }
    /// The columns whose cells name a row; each must be filled.
    fn named(self) -> &'static [&'static str] {
        match self {
            Kind::Materials => &["substance"],
            Kind::Glow => &["only", "colour", "candela"],
            Kind::OldGlow => &["model", "colour", "candela"],
            other => other.needed(),
        }
    }
    /// One of the earlier ray tracing's.
    pub fn old(self) -> bool {
        self >= Kind::OldMaterials
    }
    /// Its place in `merge/`.
    pub fn path(self) -> &'static str {
        PATHS[self as usize].0
    }
}

/// What kind of thing a substance is made of, as far as a rule asks.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Nature {
    Metal,
    /// Clear all the way through: glass, gems, clear ice, water.
    Solid,
    /// Leaf, wing, cloth, skin, hair, fur, food, ghost: never metal and never solid glass.
    Soft,
    Other,
}

/// The substances a row of Materials.tsv may name, and the light each gives (cd/m2, the least and the most).
pub const SUBSTANCES: [(&str, Nature, [f32; 2]); 77] = {
    use Nature::{Metal, Other, Soft, Solid};
    const NONE: [f32; 2] = [0.0, 0.0];
    [
        ("grass", Soft, NONE), ("leaf", Soft, NONE), ("leaf-waxy", Soft, NONE), ("petal", Soft, NONE), ("earth", Other, NONE),
        ("sand", Other, NONE), ("mud-wet", Other, NONE), ("rock", Other, NONE), ("rock-wet", Other, NONE), ("brick", Other, NONE),
        ("tile", Other, NONE), ("marble", Other, NONE), ("wood", Other, NONE), ("wood-varnished", Other, NONE), ("chrome", Metal, NONE),
        ("steel", Metal, NONE), ("steel-brushed", Metal, NONE), ("iron", Metal, NONE), ("gold", Metal, NONE), ("silver", Metal, NONE),
        ("brass", Metal, NONE), ("copper", Metal, NONE), ("painted-metal", Other, NONE), ("lacquer", Other, NONE), ("paint-matte", Other, NONE),
        ("plastic", Other, NONE), ("rubber", Other, NONE), ("cotton", Soft, NONE), ("felt", Soft, NONE), ("satin", Soft, NONE),
        ("leather", Soft, NONE), ("paper", Soft, NONE), ("skin", Soft, NONE), ("skin-smooth", Soft, NONE), ("hair", Soft, NONE),
        ("fur", Soft, NONE), ("feather", Soft, NONE), ("chitin", Other, NONE), ("bone", Other, NONE), ("eye", Other, NONE),
        ("membrane", Soft, NONE), ("wing-scales", Soft, NONE), ("ghost", Soft, [0.0, 6.0]), ("fruit-skin", Soft, NONE), ("fruit-flesh", Soft, NONE),
        ("cake", Soft, NONE), ("cream", Soft, NONE), ("glass", Solid, NONE), ("glass-pane", Other, NONE), ("glass-frosted", Other, NONE),
        ("gem", Solid, [0.0, 80.0]), ("topaz", Solid, [0.0, 80.0]), ("jade", Other, NONE), ("ice", Solid, NONE), ("ice-frosted", Other, NONE),
        ("snow", Other, NONE), ("honey", Other, [0.0, 10.0]), ("slime", Other, [0.0, 30.0]), ("bubble", Other, NONE), ("water", Solid, NONE),
        ("foam", Other, NONE), ("cloud", Other, NONE), ("lava", Other, [300.0, 3000.0]), ("lava-crust", Other, [0.0, 300.0]), ("ember", Other, [50.0, 1500.0]),
        ("star", Other, [80.0, 400.0]), ("luma", Other, [5.0, 40.0]), ("lamp", Other, [200.0, 5000.0]), ("panel", Other, [5.0, 400.0]), ("energy", Other, [50.0, 3000.0]),
        ("glow-card", Other, [5.0, 400.0]), ("mark", Other, [100.0, 100.0]), ("sky", Other, [0.0, 50000.0]), ("jelly", Other, [0.0, 30.0]), ("air", Other, [0.0, 50.0]),
        ("dark-matter", Soft, [0.0, 30.0]), ("not-drawn", Other, NONE),
    ]
};

/// A substance's nature and light, by its name.
pub fn substance(name: &str) -> Option<(Nature, [f32; 2])> {
    SUBSTANCES.iter().find(|(n, _, _)| *n == name).map(|(_, nature, light)| (*nature, *light))
}

/// What is wrong at one place of a table: the rule, the line and column (from 1), the phrase that says why and what it
/// fills in.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Fault {
    pub code: u16,
    pub line: u32,
    pub column: Option<u32>,
    pub why: &'static str,
    pub args: Vec<(&'static str, String)>,
}

/// One row: its line and its cells by column, the empty ones left out.
#[derive(Clone, Debug, PartialEq)]
pub struct Row {
    pub line: u32,
    cells: BTreeMap<&'static str, String>,
    places: BTreeMap<&'static str, u32>,
}

impl Row {
    /// The cell of `column` (a name with a space between its words), empty where there is none.
    pub fn text(&self, column: &str) -> &str {
        self.cells.get(column).map_or("", String::as_str)
    }
    /// The cell's numbers; None: an empty cell, or a word where a word may stand. The table was read, so they are as many
    /// and as large as the column allows.
    pub fn numbers(&self, column: &str) -> Option<Vec<f32>> {
        numbers(self.text(column))
    }
    pub fn number(&self, column: &str) -> Option<f32> {
        self.numbers(column).and_then(|v| v.first().copied())
    }
    fn fault(&self, code: u16, column: &'static str, why: &'static str, args: Vec<(&'static str, String)>) -> Fault {
        Fault { code, line: self.line, column: self.places.get(column).copied(), why, args }
    }
}

/// A table that read.
#[derive(Clone, Debug, PartialEq)]
pub struct Read {
    pub kind: Kind,
    /// The columns it gives, in their order.
    pub columns: Vec<&'static str>,
    pub rows: Vec<Row>,
    /// What L316 says: the header's line, each old column and what it has become (None: no longer used).
    pub old: Vec<(u32, &'static str, Option<&'static str>)>,
}

fn numbers(text: &str) -> Option<Vec<f32>> {
    if text.is_empty() {
        return None;
    }
    text.split_whitespace().map(|w| w.parse::<f32>().ok().filter(|v| v.is_finite())).collect()
}

fn range(low: f32, high: f32) -> String {
    match (low == f32::MIN, high == f32::MAX) {
        (true, true) => "0.5".to_string(),
        (false, true) => format!(">= {low}"),
        _ => format!("{low} - {high}"),
    }
}

impl Form {
    /// What the cell may hold, in signs every language reads.
    fn said(self) -> String {
        let many = |n: usize, low, high| match n {
            1 => range(low, high),
            2 => format!("a b ({})", range(low, high)),
            _ => format!("r g b ({})", range(low, high)),
        };
        match self {
            Form::Text => String::new(),
            Form::Numbers(n, low, high) => many(n, low, high),
            Form::Words(words) => words.join(" | "),
            Form::Either(words, n, low, high) => format!("{} | {}", words.join(" | "), many(n, low, high)),
        }
    }
    fn holds(self, cell: &str) -> bool {
        let word = |words: &[&str]| words.iter().any(|w| w.eq_ignore_ascii_case(cell));
        let many = |n: usize, low: f32, high: f32| numbers(cell).is_some_and(|v| v.len() == n && v.iter().all(|x| (low..=high).contains(x)));
        match self {
            Form::Text => true,
            Form::Numbers(n, low, high) => many(n, low, high),
            Form::Words(words) => word(words),
            Form::Either(words, n, low, high) => word(words) || many(n, low, high),
        }
    }
}

/// The most faults one table gives: past them its author mends what it is told first.
const FAULTS_MOST: usize = 100;

/// Reads a table whole, or says every fault of it. `text` is the file's, a byte order mark allowed.
pub fn read(kind: Kind, text: &str) -> Result<Read, Vec<Fault>> {
    let text = text.trim_start_matches('\u{feff}');
    let columns = kind.columns();
    let mut head: Option<(u32, Vec<&'static Column>)> = (kind == Kind::OldGlow).then(|| (1, columns.iter().collect()));
    let mut faults: Vec<Fault> = Vec::new();
    let mut rows: Vec<Row> = Vec::new();
    for (line, full) in (1u32..).zip(text.lines()) {
        if faults.len() >= FAULTS_MOST {
            break;
        }
        let full = full.trim_end_matches('\r');
        if full.trim().is_empty() || full.starts_with('#') {
            continue;
        }
        // Each cell with the column (from 1) its text begins at.
        let mut at = 1u32;
        let cells: Vec<(u32, &str)> = full
            .split('\t')
            .map(|cell| {
                let begins = at + cell.chars().take_while(|c| c.is_whitespace()).count() as u32;
                at += cell.chars().count() as u32 + 1;
                (begins, cell.trim())
            })
            .collect();
        let Some((_, names)) = &head else {
            let mut found: Vec<&'static Column> = Vec::new();
            for (place, cell) in &cells {
                let fault = |why, expected: String| Fault { code: 311, line, column: Some(*place), why, args: vec![("found", cell.to_string()), ("expected", expected)] };
                let name = cell.to_ascii_lowercase().replace('_', " ");
                match columns.iter().find(|c| c.name == name) {
                    None => faults.push(fault("Rt.Column", columns.iter().map(|c| c.name.replace(' ', "_")).collect::<Vec<_>>().join(", "))),
                    Some(c) if found.iter().any(|f| f.name == c.name) => faults.push(fault("Rt.ColumnTwice", String::new())),
                    Some(c) => found.push(c),
                }
            }
            if !faults.is_empty() {
                return Err(faults); // a row under a header that did not read is under the wrong names
            }
            if let Some(missing) = kind.needed().iter().find(|n| !found.iter().any(|f| f.name == **n)) {
                return Err(vec![Fault { code: 311, line, column: None, why: "Rt.NoColumn", args: vec![("expected", missing.replace(' ', "_"))] }]);
            }
            head = Some((line, found));
            continue;
        };
        // The earlier ray tracing's readers of these took no notice of cells past the header.
        let more = matches!(kind, Kind::OldMaterials | Kind::OldWater | Kind::OldGlow);
        if cells.len() > names.len() && !more {
            let args = vec![("found", cells.len().to_string()), ("expected", names.len().to_string())];
            faults.push(Fault { code: 311, line, column: Some(cells[names.len()].0), why: "Rt.Cells", args });
            continue;
        }
        let mut row = Row { line, cells: BTreeMap::new(), places: BTreeMap::new() };
        let before = faults.len();
        for (column, (place, cell)) in names.iter().zip(&cells).filter(|(_, (_, cell))| !cell.is_empty()) {
            if !column.form.holds(cell) {
                let args = vec![("name", column.name.replace(' ', "_")), ("found", cell.to_string()), ("expected", column.form.said())];
                faults.push(Fault { code: 311, line, column: Some(*place), why: "Rt.Value", args });
            }
            row.cells.insert(column.name, cell.to_string());
            row.places.insert(column.name, *place);
        }
        if let Some(unnamed) = kind.named().iter().find(|n| row.text(n).is_empty()) {
            faults.push(Fault { code: 311, line, column: None, why: "Rt.NoName", args: vec![("expected", unnamed.replace(' ', "_"))] });
        }
        if faults.len() == before {
            check_row(kind, &row, &mut faults);
        }
        rows.push(row);
    }
    let Some((line, names)) = head else {
        return Err(vec![Fault { code: 311, line: 1, column: None, why: "Rt.NoHeader", args: Vec::new() }]);
    };
    if faults.is_empty() {
        check_rows(kind, &rows, &mut faults);
    }
    if !faults.is_empty() {
        faults.truncate(FAULTS_MOST);
        return Err(faults);
    }
    // Only a column some row fills: an empty one changes nothing.
    let old = names
        .iter()
        .filter(|c| rows.iter().any(|r| !r.text(c.name).is_empty()))
        .filter_map(|c| match c.now {
            Now::Here => None,
            Now::Becomes(what) => Some((line, c.name, Some(what))),
            Now::Gone => Some((line, c.name, None)),
        })
        .collect();
    Ok(Read { kind, columns: names.iter().map(|c| c.name).collect(), rows, old })
}

/// A table from its file's bytes: text that is not UTF-8 is a fault at the line it stops at.
pub fn read_bytes(kind: Kind, bytes: &[u8]) -> Result<Read, Vec<Fault>> {
    match std::str::from_utf8(bytes) {
        Ok(text) => read(kind, text),
        Err(error) => {
            let line = 1 + bytes[..error.valid_up_to()].iter().filter(|b| **b == b'\n').count() as u32;
            Err(vec![Fault { code: 311, line, column: None, why: "Rt.NotText", args: Vec::new() }])
        }
    }
}

fn direction(text: &str) -> Option<(Vec<f32>, f32)> {
    let v = numbers(text).filter(|v| v.len() == 3)?;
    let length = v.iter().map(|x| x * x).sum::<f32>().sqrt();
    Some((v, length))
}

/// What one row says, past each cell's own form.
fn check_row(kind: Kind, row: &Row, faults: &mut Vec<Fault>) {
    let value = |column: &'static str, expected: &str| {
        row.fault(311, column, "Rt.Value", vec![("name", column.replace(' ', "_")), ("found", row.text(column).to_string()), ("expected", expected.to_string())])
    };
    match kind {
        Kind::Materials => {
            let signature = row.text("signature");
            if !signature.is_empty() && (signature.len() != 16 || !signature.bytes().all(|b| b.is_ascii_hexdigit())) {
                faults.push(value("signature", "0123456789abcdef"));
            }
            if signature.is_empty() && row.text("only").is_empty() {
                faults.push(row.fault(311, "only", "Rt.NoName", vec![("expected", "only".to_string())]));
            }
            let name = row.text("substance");
            match substance(name) {
                None => faults.push(value("substance", &SUBSTANCES.map(|s| s.0).join(", "))),
                Some((nature, light)) => check_set(row, name, nature, light, faults),
            }
        }
        Kind::Glow | Kind::OldGlow => {
            if kind == Kind::OldGlow && row.text("colour").eq_ignore_ascii_case("own") && row.text("colour") != "own" {
                faults.push(value("colour", "own | r g b (>= 0)")); // the one word of these tables read by its case
            }
            if let Some(spot) = row.numbers("spot").filter(|s| !(s[0] > 0.0 && s[0] <= s[1])) {
                faults.push(value("spot", &format!("0 < {} <= {} <= 90", spot[0], spot[1])));
            }
        }
        Kind::Water => {
            let fluid = row.text("fluid");
            if !fluid.is_empty() && !fluid.eq_ignore_ascii_case("water") {
                faults.push(row.fault(314, "fluid", "Rt.NotWater", vec![("found", fluid.to_string())]));
            }
        }
        Kind::OldStages => {
            let sun = row.text("sun");
            if !sun.is_empty() && !["auto", "object", "key", "none"].iter().any(|w| w.eq_ignore_ascii_case(sun)) {
                // One space between, as the reader of these tables has always had it.
                let three = sun.split(' ').count() == 3 && direction(sun).is_some_and(|(_, length)| length > 1e-4);
                if !three {
                    faults.push(value("sun", "auto | object | key | none | x y z"));
                }
            }
            let colour = row.text("air colour");
            if !colour.is_empty() && colour.split(' ').count() != 3 {
                faults.push(value("air colour", "r g b (0 - 1)"));
            }
            if let (Some(low), Some(high)) = (row.number("exposure low"), row.number("exposure high")) {
                if high < low {
                    faults.push(value("exposure high", &format!(">= {low}")));
                }
            }
        }
        _ => {}
    }
}

/// A Materials row's `set`: what it changes of its substance, `name=value` with a space between.
fn check_set(row: &Row, name: &str, nature: Nature, light: [f32; 2], faults: &mut Vec<Fault>) {
    const KNOWN: &str = "rough= aniso= brush= coat= coat_rough= spread= film= depth= emission= albedo=r,g,b through=r,g,b f0=art wet=mask proxy=";
    for word in row.text("set").split_ascii_whitespace() {
        let (key, text) = word.split_once('=').unwrap_or((word, ""));
        let number = text.parse::<f32>().ok().filter(|v| v.is_finite());
        let colour: Option<Vec<f32>> = text.split(',').map(|w| w.parse::<f32>().ok().filter(|v| (0.0..=1.0).contains(v))).collect::<Option<_>>().filter(|v: &Vec<f32>| v.len() == 3);
        let mut add = |code: u16, why, expected: String| {
            faults.push(row.fault(code, "set", why, vec![("name", key.to_string()), ("found", text.to_string()), ("expected", expected)]));
        };
        let mut within = |low: f32, high: f32| {
            if !number.is_some_and(|v| (low..=high).contains(&v)) {
                add(311, "Rt.Value", range(low, high));
            }
        };
        match key {
            "rough" | "brush" | "coat" | "coat_rough" | "spread" => within(0.0, 1.0),
            "aniso" => within(-1.0, 1.0),
            "film" => within(0.0, 4000.0),
            "depth" => within(0.0, 4095.0),
            "emission" => match number {
                Some(v) if !(light[0]..=light[1]).contains(&v) => add(312, "Rt.Range", range(light[0], light[1])),
                Some(_) => {}
                None => within(0.0, EMISSION_MOST),
            },
            "albedo" => match &colour {
                None => add(311, "Rt.Value", "r,g,b".to_string()),
                // What is darker than coal or whiter than fresh snow is a light or a hole, not a surface.
                Some(v) if v.iter().all(|x| *x < 0.02) || v.iter().any(|x| *x > 0.9) => add(312, "Rt.Range", "0.02 - 0.9".to_string()),
                Some(_) => {}
            },
            "through" if colour.is_none() => add(311, "Rt.Value", "r,g,b".to_string()),
            "through" => {}
            "f0" if text == "art" => match nature {
                Nature::Metal => {}
                Nature::Soft => add(313, "Rt.Nature", name.to_string()),
                _ => add(312, "Rt.Range", "0.02 - 0.08".to_string()),
            },
            // A metal's reflectance is its substance's: a number of one's own is no metal there is.
            "f0" => {
                let metals: Vec<&str> = SUBSTANCES.iter().filter(|s| s.1 == Nature::Metal).map(|s| s.0).collect();
                add(312, "Rt.Range", if nature == Nature::Metal { metals.join(", ") } else { "0.02 - 0.08".to_string() })
            }
            "wet" if text == "mask" => {}
            "wet" => add(311, "Rt.Value", "mask".to_string()),
            "proxy" if ["tube", "ring", "spot", "quad"].contains(&text) => {}
            "proxy" => add(311, "Rt.Value", "tube | ring | spot | quad".to_string()),
            _ => faults.push(row.fault(311, "set", "Rt.Value", vec![("name", "set".to_string()), ("found", word.to_string()), ("expected", KNOWN.to_string())])),
        }
    }
}

const BODIES_MOST: usize = 4;
const PORTALS_MOST: usize = 8;
const PHASES_MOST: usize = 4;

/// What the rows say together.
fn check_rows(kind: Kind, rows: &[Row], faults: &mut Vec<Fault>) {
    if kind == Kind::Celestial {
        return check_skies(rows, faults);
    }
    // Two rows for one thing, where the readers have never taken the first or the last of them.
    if matches!(kind, Kind::OldMaterials | Kind::OldGlow | Kind::OldWater) {
        return;
    }
    let mut seen: BTreeMap<String, u32> = BTreeMap::new();
    for row in rows {
        let key = key(kind, row);
        if let Some(first) = seen.get(&key) {
            faults.push(row.fault(311, kind.named()[0], "Rt.Again", vec![("found", key.replace('\u{1f}', " ")), ("first", first.to_string())]));
        } else {
            seen.insert(key, row.line);
        }
    }
}

fn check_skies(rows: &[Row], faults: &mut Vec<Fault>) {
    struct Stage<'r> {
        name: &'r str,
        interior: bool,
        sky: Vec<&'r str>,
        suns: usize,
        bodies: usize,
        portals: usize,
        phases: BTreeSet<&'r str>,
    }
    let mut seen: BTreeMap<String, u32> = BTreeMap::new();
    let mut stage: Option<Stage> = None;
    for row in rows {
        let (name, what) = (row.text("stage"), row.text("row").to_ascii_lowercase());
        let value = |column: &'static str, expected: &str| {
            row.fault(311, column, "Rt.Value", vec![("name", column.to_string()), ("found", row.text(column).to_string()), ("expected", expected.to_string())])
        };
        if row.numbers("exposure").is_some_and(|e| e[0] > e[1]) {
            faults.push(value("exposure", "a <= b (1 - 10000)"));
        }
        if matches!(what.as_str(), "stage" | "interior") {
            if let Some(first) = seen.insert(name.to_ascii_lowercase(), row.line) {
                faults.push(row.fault(311, "stage", "Rt.Again", vec![("found", name.to_string()), ("first", first.to_string())]));
            }
            if name.len() >= 32 {
                faults.push(value("stage", "< 32"));
            }
            if row.text("exposure").is_empty() {
                faults.push(value("exposure", "a <= b (1 - 10000)"));
            }
            let sky = row.text("of").split_ascii_whitespace().collect();
            stage = Some(Stage { name, interior: what == "interior", sky, suns: 0, bodies: 0, portals: 0, phases: BTreeSet::new() });
            continue;
        }
        let Some(of) = stage.as_mut().filter(|s| s.name == name) else {
            faults.push(row.fault(311, "stage", "Rt.NoStage", vec![("found", name.to_string())]));
            continue;
        };
        let most = |most: usize| row.fault(311, "row", "Rt.Most", vec![("name", what.clone()), ("stage", name.to_string()), ("expected", most.to_string())]);
        if row.text("light").is_empty() {
            faults.push(value("light", "r g b (>= 0)"));
        }
        if what == "phase" {
            let id = row.text("of");
            if !id.parse::<u32>().is_ok_and(|n| n > 0) || !of.phases.insert(id) {
                faults.push(value("of", "1, 2, 3, 4"));
            }
            if of.phases.len() > PHASES_MOST {
                faults.push(most(PHASES_MOST));
            }
            if row.number("sky").is_some_and(|v| v > 100.0) {
                faults.push(value("sky", "0 - 100"));
            }
            continue;
        }
        if !row.number("radius").is_some_and(|r| r > 0.0) {
            faults.push(value("radius", "0.1 - 89"));
        }
        let (portal, toward) = (what == "portal", row.text("toward"));
        let painted = toward.eq_ignore_ascii_case("mesh") && !portal && !row.text("of").is_empty();
        if !painted {
            match direction(toward) {
                Some((_, length)) if (length - 1.0).abs() <= 0.002 => {}
                Some((_, length)) => {
                    let args = vec![("found", toward.to_string()), ("length", format!("{length:.4}")), ("stage", name.to_string())];
                    faults.push(row.fault(315, "toward", "Rt.Toward", args));
                }
                None => faults.push(row.fault(315, "toward", "Rt.NoDirection", vec![("found", toward.to_string()), ("stage", name.to_string())])),
            }
        }
        if portal {
            of.portals += 1;
            if !of.interior || of.portals > PORTALS_MOST {
                faults.push(most(if of.interior { PORTALS_MOST } else { 0 }));
            }
            continue;
        }
        of.bodies += 1;
        if of.interior || of.bodies > BODIES_MOST {
            faults.push(most(if of.interior { 0 } else { BODIES_MOST }));
        }
        if matches!(what.as_str(), "sun" | "sky-sun") {
            of.suns += 1;
            if of.suns == 2 {
                faults.push(row.fault(315, "row", "Rt.Suns", vec![("stage", name.to_string())]));
            }
        }
        // The painted body is a material of one of the stage's own skies.
        let body = row.text("of");
        if !body.is_empty() && !body.split_once('/').is_some_and(|(model, material)| of.sky.contains(&model) && !material.is_empty()) {
            faults.push(value("of", &of.sky.iter().map(|s| format!("{s}/...")).collect::<Vec<_>>().join(" | ")));
        }
    }
}

/// What a row is for, lower case: two mods' rows with one key are one row (L318). An old table's key is that of the row
/// it becomes.
pub fn key(kind: Kind, row: &Row) -> String {
    let join = |a: &str, b: &str| format!("{}\u{1f}{}", row.text(a), row.text(b)).to_lowercase();
    match kind {
        Kind::Materials => join("signature", "only"),
        Kind::OldMaterials => format!("\u{1f}{}/{}", row.text("model"), row.text("material")).to_lowercase(), // it has no signature
        Kind::Glow => row.text("only").to_lowercase(),
        Kind::OldGlow => row.text("model").to_lowercase(),
        Kind::Water => join("stage", "body"),
        Kind::OldWater => join("model", "material"),
        Kind::Celestial | Kind::OldStages => row.text("stage").to_lowercase(),
        Kind::OldEffects => row.text("effect").to_lowercase(),
    }
}

/// What a row of `kind` sets, among every table's rows: the table it ends in and its `key`.
pub fn row_key(kind: Kind, row: &Row) -> String {
    format!("{}\u{1f}{}", becomes_kind(kind).path(), key(kind, row))
}

/// What the table at a `merge/` path sets, each row once, in order: what two mods both set is where they meet (L318).
/// None: no table of these, or one with a fault.
pub fn row_keys(path: &str, bytes: &[u8]) -> Option<BTreeSet<String>> {
    let kind = kind_of(path)?;
    Some(read_bytes(kind, bytes).ok()?.rows.iter().map(|row| row_key(kind, row)).collect())
}

/// The table the rows of `kind` end in.
pub fn becomes_kind(kind: Kind) -> Kind {
    match kind {
        Kind::OldMaterials => Kind::Materials,
        Kind::OldGlow => Kind::Glow,
        other => other,
    }
}

/// An old table's row in the form of the new table (`becomes_kind`), its cells by column: a model and a material that
/// end in `*` stay so, and the cook gives the row to each material that begins so. None: nothing of the row is kept, or
/// its table's rows need the game to say where they go (a water's body, a stage's record), which the cook has.
pub fn converted(kind: Kind, row: &Row) -> Option<Vec<(&'static str, String)>> {
    match kind {
        Kind::OldMaterials => {
            let (class, metal) = (row.text("class").to_ascii_lowercase(), row.text("kind").to_ascii_lowercase());
            let substance = match (class.as_str(), metal.as_str()) {
                (_, "gold" | "silver" | "copper" | "iron" | "chrome" | "brass") if class != "gloss" => metal.as_str(),
                (_, "platinum") if class != "gloss" => "silver",
                ("metal", _) => "steel",
                ("gloss", _) => "lacquer",
                ("glass", _) => "glass-pane",
                ("water", _) => "water",
                ("water_foam", _) => "foam",
                ("emissive", _) => "panel",
                ("cutout" | "translucent", _) => "paper",
                ("dielectric" | "ramp" | "painted", _) => "paint-matte",
                _ => return None, // a row that changes no class keeps the game's own row
            };
            let mut set = Vec::new();
            if let Some(rough) = row.number("roughness").filter(|_| substance != "water") {
                set.push(format!("rough={}", rough.clamp(0.0, 1.0)));
            }
            if let Some(depth) = row.number("thickness").filter(|v| *v > 0.0) {
                set.push(format!("depth={}", depth.min(4095.0)));
            }
            Some(vec![
                ("only", format!("{}/{}", row.text("model"), row.text("material"))),
                ("substance", substance.to_string()),
                ("set", set.join(" ")),
                ("state", "proposed".to_string()),
                ("reason", row.text("note").to_string()),
            ])
        }
        // A negative strength and a `class:` row scale the lights the earlier ray tracing guessed at; there are none now.
        Kind::OldGlow if row.number("candela").is_some_and(|c| c >= 0.0) && !row.text("model").contains(':') => {
            Some(["only", "colour", "candela", "spot"].iter().map(|c| (*c, row.text(if *c == "only" { "model" } else { c }).to_string())).collect())
        }
        _ => None,
    }
}

impl Read {
    /// The table as it was read, each row on its own line: for a reader of the kind's columns that takes its cells from this
    /// one's rather than from the file.
    pub fn plain(&self) -> String {
        // The earlier glow table has no header: its columns are by place.
        let mut lines = if self.kind == Kind::OldGlow { Vec::new() } else { vec![self.columns.join("\t")] };
        for row in &self.rows {
            lines.resize(lines.len().max(row.line as usize - 1), String::new());
            let cells: Vec<&str> = self.columns.iter().map(|n| row.text(n)).collect();
            lines.push(cells.join("\t").trim_end_matches('\t').to_string());
        }
        lines.join("\n") + "\n"
    }
}

/// `rows` as a table of `kind`.
pub fn written(kind: Kind, rows: &[Vec<(&'static str, String)>]) -> String {
    let names: Vec<&str> = kind.columns().iter().map(|c| c.name).collect();
    let mut out = names.join("\t") + "\n";
    for row in rows {
        let cells: Vec<&str> = names.iter().map(|n| row.iter().find(|(c, _)| c == n).map_or("", |(_, text)| text.as_str())).collect();
        out.push_str(cells.join("\t").trim_end());
        out.push('\n');
    }
    out
}

#[cfg(test)]
#[path = "tables_tests.rs"]
mod tests;
