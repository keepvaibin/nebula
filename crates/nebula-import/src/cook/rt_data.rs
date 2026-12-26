//! Ray tracing's two tables of text, cooked into the pak and read by the renderer: `NebulaData/RtStages.tsv` (each
//! stage's numbers: sun, light gains, air, how clear its water is) and `NebulaData/RtEffects.tsv` (the
//! particle effects that are lights). The cooker ships data/rt_stages.tsv and data/rt_effects.tsv; a mod pack's
//! `merge/NebulaData/RtStages.tsv` and `RtEffects.tsv` layer over them (merge).
//!
//! One parser a table (`parse`), used for the shipped table at cook time, for the game's table a pack starts from and
//! for the pack's own table. Tab-separated, a header row naming the columns (any case, `_` or a space between the words
//! of a name), `#` and empty lines skipped, a row may be shorter than the header (the cells it leaves out are empty).
//! The renderer's reader (the old runtime/src/render/rt_materials.cpp, RtStageTable and RtEffectTable) clamped what it
//! read and ignored what it did not know; this parser refuses both, so what is cooked is what the renderer reads as it
//! is. A table with a fault is refused whole, naming its file and line.

use anyhow::{bail, Context, Result};

/// Where the pak holds the tables (the renderer's kRtStagesPath and kRtEffectsPath).
pub const STAGES_PATH: &str = "NebulaData/RtStages.tsv";
pub const EFFECTS_PATH: &str = "NebulaData/RtEffects.tsv";
/// The tables this cooker ships.
pub const STAGES: &str = include_str!("../../data/rt_stages.tsv");
pub const EFFECTS: &str = include_str!("../../data/rt_effects.tsv");

/// Which table.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Table {
    Stages,
    Effects,
}

/// The columns of a stage table (the `note` says what a picture showed; the renderer does not read it).
const STAGE_COLUMNS: [&str; 15] = [
    "stage", "sun", "sun gain", "sun size", "ambient gain", "sky gain", "air", "air colour", "water clear",
    "wave scale", "shadow sets", "note", "water hue", "sky hue", "water",
];
/// Columns a pack's stage table may still carry that no longer do anything, and are left out as it is read: the stage's
/// white is celestial.tsv's (its exposure).
const RETIRED_STAGE_COLUMNS: [&str; 2] = ["exposure low", "exposure high"];
/// The columns of an effect table.
const EFFECT_COLUMNS: [&str; 6] = ["effect", "class", "luminance", "behaviour", "shape", "owner"];

/// The words of an effect's `class`: what kind of light it is, as the table says it.
pub const EFFECT_CLASSES: [&str; 23] = [
    "beam or laser", "cannon flash", "cutscene effect", "dark or shadow", "debris, shard or leaf", "electricity", "explosion or fuse", "fire or lava",
    "glow or lamp", "ice or crystal sparkle", "impact flash", "launch or pull star", "luma or magic", "mark, emote or screen", "motion streak", "not added to the picture", "pick-up glow", "signal or energy",
    "smoke, steam or dust", "spin of the player", "star sparkle", "warp or appearance", "water",
];
/// The words of an effect's `behaviour`: how its light moves (empty: steady).
pub const EFFECT_BEHAVIOURS: [&str; 6] = ["steady", "flicker", "pulse", "flash", "streak", "own"];
/// The words of an effect's `shape`: what the tracer draws its particles as (empty: the game's flat sprite). A bubble:
/// a round air or soap bubble the renderer draws, while tracing, as a refractive sphere in place of its flat quad.
/// Film: a soap bubble, never under water, a sphere on a stage with water too. Flat: named for a bubble and rightly the
/// game's sprite (a fizz of specks, a foam card, a ripple, a fire in a bubble). Drop, spray: water drawn anew as drops in air, one a
/// sprite, or a small cloud of them where the sprite paints a cloud of dots. Veil: the steam about a clear jet of water, thin.
/// Fizz: such a cloud of air bubbles.
pub const EFFECT_SHAPES: [&str; 7] = ["bubble", "film", "flat", "drop", "spray", "veil", "fizz"];
/// The words of a stage's `sun`, besides a direction of three numbers (empty: auto).
pub const SUN_WORDS: [&str; 4] = ["auto", "object", "key", "none"];

impl Table {
    fn columns(self) -> &'static [&'static str] {
        match self {
            Table::Stages => &STAGE_COLUMNS,
            Table::Effects => &EFFECT_COLUMNS,
        }
    }

    /// The column whose cell names a row.
    fn key(self) -> &'static str {
        self.columns()[0]
    }

    /// The columns a table must have: a pack's table of effects may leave out the luminance of every row (and keep the
    /// game's), a whole table may not.
    fn needed(self, partial: bool) -> &'static [&'static str] {
        match (self, partial) {
            (Table::Stages, _) => &["stage"],
            (Table::Effects, true) => &["effect"],
            (Table::Effects, false) => &["effect", "luminance"],
        }
    }

    /// The shipped table's text.
    pub fn shipped(self) -> &'static str {
        match self {
            Table::Stages => STAGES,
            Table::Effects => EFFECTS,
        }
    }

    /// Where the pak holds it.
    pub fn path(self) -> &'static str {
        match self {
            Table::Stages => STAGES_PATH,
            Table::Effects => EFFECTS_PATH,
        }
    }
}

impl Table {
    /// The shipped table as the pak holds it: checked by `parse` (a cooker whose table has a fault does not cook), its
    /// lines ended by `\n` whatever the checkout's line endings were, so every cook writes the same bytes.
    pub fn shipped_bytes(self) -> Result<Vec<u8>> {
        self.checked_bytes(self.shipped())
    }

    /// `text` as the pak holds a table of this kind, if the parser reads it whole (the cooker's own data is named in
    /// what is refused).
    fn checked_bytes(self, text: &str) -> Result<Vec<u8>> {
        let name = self.path().rsplit('/').next().unwrap_or_default();
        parse(self, text, &format!("the cooker's data for {name}"), false)?;
        Ok(text.replace("\r\n", "\n").into_bytes())
    }
}

/// One row: the line it is on and its cells (trimmed), one for each column of the header, empty where the row is short.
#[derive(Clone, Debug, PartialEq)]
pub struct Row {
    pub line: usize,
    pub cells: Vec<String>,
}

/// A table read: its header's column names (lower case, `_` as a space) and its rows in file order.
#[derive(Clone, Debug, PartialEq)]
pub struct Parsed {
    pub table: Table,
    pub head: Vec<String>,
    pub rows: Vec<Row>,
}

impl Parsed {
    fn column(&self, name: &str) -> Option<usize> {
        self.head.iter().position(|h| h == name)
    }

    /// The row's cell of the column `name` (empty where the table has no such column).
    pub fn cell<'a>(&self, row: &'a Row, name: &str) -> &'a str {
        self.column(name).map_or("", |c| row.cells[c].as_str())
    }

    /// The row named `key`, in any case (the renderer hashes an effect's name in lower case, and a stage's name is one
    /// place in the game whatever its case).
    pub fn find(&self, key: &str) -> Option<&Row> {
        let at = self.column(self.table.key())?;
        self.rows.iter().find(|r| r.cells[at].eq_ignore_ascii_case(key))
    }
}

/// A number of the column `name` from `low` to `high`, as the row's cell says it.
fn number(at: &str, name: &str, cell: &str, low: f32, high: f32) -> Result<f32> {
    cell.parse::<f32>()
        .ok()
        .filter(|v| v.is_finite() && (low..=high).contains(v))
        .with_context(|| format!("{at}: {name} {cell:?} is not a number from {low} to {high}"))
}

/// A stage row's cells, as the renderer reads them: a refusal names `at` (the file, the line and the stage).
/// The kinds of water a stage may have (runtime water_plan.h WaterKind, in its order).
pub const WATER_WORDS: [&str; 5] = ["sea", "lagoon", "fresh", "cave", "still"];

/// The kind of water the shipped table gives `stage` (lower case; "sea" where it names none).
pub fn shipped_water(stage: &str) -> String {
    parse(Table::Stages, STAGES, "rt_stages.tsv", false)
        .ok()
        .and_then(|p| p.find(stage).map(|r| p.cell(r, "water").to_ascii_lowercase()))
        .filter(|w| !w.is_empty())
        .unwrap_or_else(|| "sea".into())
}

fn check_stage(parsed: &Parsed, row: &Row, at: &str) -> Result<()> {
    let cell = |name: &str| parsed.cell(row, name);
    let sun = cell("sun").to_ascii_lowercase();
    if !sun.is_empty() && !SUN_WORDS.contains(&sun.as_str()) {
        // A direction toward the sun: three numbers, one space between, not all zero.
        let parts: Vec<Option<f32>> = sun.split(' ').map(|p| p.parse::<f32>().ok().filter(|v| v.is_finite())).collect();
        let length = parts.iter().flatten().map(|v| v * v).sum::<f32>().sqrt();
        if parts.len() != 3 || parts.iter().any(Option::is_none) || length <= 1e-4 {
            bail!("{at}: sun {:?} is not one of {} or three numbers (the direction toward the sun, not all 0)", cell("sun"), SUN_WORDS.join(", "));
        }
    }
    for (name, low, high) in [
        ("sun gain", 0.0, 4.0),
        ("sun size", 0.0, 0.2),
        ("ambient gain", 0.0, 4.0),
        ("sky gain", 0.0, 4.0),
        ("air", 0.0, 0.01),
        ("water clear", 1.0, 100000.0),
        ("wave scale", 0.01, 1.0),
        ("water hue", 0.0, 1.0),
        ("sky hue", 0.0, 1.0),
    ] {
        if !cell(name).is_empty() {
            number(at, &name.replace(' ', "_"), cell(name), low, high)?;
        }
    }
    let air_colour = cell("air colour");
    if !air_colour.is_empty() {
        // The share of red, green and blue the air's particles scatter: three numbers 0 to 1, one space between.
        let parts: Vec<Option<f32>> = air_colour.split(' ').map(|p| p.parse::<f32>().ok().filter(|v| v.is_finite() && (0.0..=1.0).contains(v))).collect();
        if parts.len() != 3 || parts.iter().any(Option::is_none) {
            bail!("{at}: air_colour {air_colour:?} is not three numbers from 0 to 1 (the share of red, green and blue the air scatters)");
        }
    }
    if !cell("water").is_empty() && !WATER_WORDS.iter().any(|w| cell("water").eq_ignore_ascii_case(w)) {
        bail!("{at}: water {:?} is not one of {}", cell("water"), WATER_WORDS.join(", "));
    }
    if !cell("shadow sets").is_empty() && !cell("shadow sets").eq_ignore_ascii_case("keep") {
        bail!("{at}: shadow_sets {:?} is not keep or empty", cell("shadow sets"));
    }
    Ok(())
}

/// An effect row's cells, as the renderer reads them. `complete`: the row stands alone (its luminance is given), as
/// every row of a shipped table does and every row of the table a pack's rows were laid over.
fn check_effect(parsed: &Parsed, row: &Row, at: &str, complete: bool) -> Result<()> {
    let cell = |name: &str| parsed.cell(row, name);
    if cell("luminance").is_empty() {
        if complete {
            bail!("{at}: a row needs a luminance");
        }
    } else {
        number(at, "luminance", cell("luminance"), 0.0, 100000.0)?;
    }
    let class = cell("class").to_ascii_lowercase();
    if !class.is_empty() && !EFFECT_CLASSES.contains(&class.as_str()) {
        bail!("{at}: class {:?} is not one of {}", cell("class"), EFFECT_CLASSES.join("; "));
    }
    let behaviour = cell("behaviour").to_ascii_lowercase();
    if !behaviour.is_empty() && !EFFECT_BEHAVIOURS.contains(&behaviour.as_str()) {
        bail!("{at}: behaviour {:?} is not one of {}", cell("behaviour"), EFFECT_BEHAVIOURS.join(", "));
    }
    let shape = cell("shape").to_ascii_lowercase();
    if !shape.is_empty() && !EFFECT_SHAPES.contains(&shape.as_str()) {
        bail!("{at}: shape {:?} is not one of {}", cell("shape"), EFFECT_SHAPES.join(", "));
    }
    Ok(())
}

/// The table as its text says it, its file named `label` in what it refuses. `partial`: a pack's table, whose rows may
/// leave a cell empty to keep the one below (an effect's luminance too); else every row of an effect has its luminance.
/// A column the table does not have, a column twice, a missing key column, a row without a name or a name twice (in any
/// case), a number out of its range, a word that is not one of the table's are refused, naming the line and the row.
pub fn parse(table: Table, text: &str, label: &str, partial: bool) -> Result<Parsed> {
    let text = text.trim_start_matches('\u{feff}');
    let mut parsed = Parsed { table, head: Vec::new(), rows: Vec::new() };
    let mut has_head = false;
    let mut retired: Vec<usize> = Vec::new();  // cells of a pack's retired columns
    for (number, line) in text.lines().enumerate() {
        let (number, line) = (number + 1, line.trim_end_matches('\r'));
        if line.trim().is_empty() || line.starts_with('#') {
            continue;
        }
        let cells: Vec<&str> = line.split('\t').collect();
        if !has_head {
            let mut names: Vec<String> = cells.iter().map(|c| c.trim().to_ascii_lowercase().replace('_', " ")).collect();
            if partial && table == Table::Stages {
                retired = (0..names.len()).filter(|&i| RETIRED_STAGE_COLUMNS.contains(&names[i].as_str())).collect();
                names = names.into_iter().filter(|n| !RETIRED_STAGE_COLUMNS.contains(&n.as_str())).collect();
            }
            if let Some(unknown) = names.iter().find(|n| !table.columns().contains(&n.as_str())) {
                let known: Vec<String> = table.columns().iter().map(|c| c.replace(' ', "_")).collect();
                bail!("{label} line {number}: the column {unknown:?} is not one of {}", known.join(", "));
            }
            for needed in table.needed(partial) {
                if !names.iter().any(|n| n == needed) {
                    bail!("{label} line {number}: no {} column", needed.replace(' ', "_"));
                }
            }
            if let Some(again) = names.iter().enumerate().find(|(i, n)| names[..*i].contains(n)) {
                bail!("{label} line {number}: the column {:?} is given twice", again.1);
            }
            parsed.head = names;
            has_head = true;
            continue;
        }
        if cells.len() > parsed.head.len() + retired.len() {
            bail!("{label} line {number}: the row has {} cells, the header {} columns", cells.len(), parsed.head.len() + retired.len());
        }
        // A retired column does nothing, but what it holds is still read as it was (the pack check reads it so).
        for text in retired.iter().filter_map(|&i| cells.get(i)).map(|c| c.trim()).filter(|c| !c.is_empty()) {
            if !text.parse::<f32>().is_ok_and(|v| (1.0..=10000.0).contains(&v)) {
                bail!("{label} line {number}: an exposure of {text:?} is not a number from 1 to 10000");
            }
        }
        let cells: Vec<&str> = cells.iter().enumerate().filter(|(i, _)| !retired.contains(i)).map(|(_, c)| *c).collect();
        let mut row = Row { line: number, cells: cells.iter().map(|c| c.trim().to_string()).collect() };
        row.cells.resize(parsed.head.len(), String::new());
        let key = parsed.cell(&row, table.key()).to_string();
        if key.is_empty() {
            bail!("{label} line {number}: a row needs its {}", table.key());
        }
        if let Some(first) = parsed.find(&key) {
            bail!("{label} line {number} ({key}): the {} is already a row of line {}", table.key(), first.line);
        }
        let at = format!("{label} line {number} ({key})");
        match table {
            Table::Stages => check_stage(&parsed, &row, &at)?,
            Table::Effects => check_effect(&parsed, &row, &at, !partial)?,
        }
        parsed.rows.push(row);
    }
    if !has_head {
        bail!("{label}: no header row");
    }
    Ok(parsed)
}

/// `base` (the game's table) with the rows of `pack` laid over it: a row of the pack's for a stage or effect the base
/// has stands over that row, cell by cell (an empty cell keeps the base's), in the base's line; a row for one it lacks
/// is added after the base's rows, a new effect with its luminance. Every other line of the base stays as it is. Where
/// several packs have rows, each is laid over what the earlier ones made (the plan's order: the later layer decides),
/// so the renderer finds each row once, whole. `label` names the pack's file in what is refused; the base is read as a
/// shipped table is.
pub fn merge(table: Table, base: &str, pack: &str, label: &str) -> Result<String> {
    let base = base.trim_start_matches('\u{feff}');
    let game = parse(table, base, &format!("the game's {}", table.path()), false)?;
    let pack = parse(table, pack, label, true)?;
    for name in pack.head.iter().filter(|n| !game.head.contains(n)) {
        bail!("{label}: the column {:?} is not one of the game's table ({})", name.replace(' ', "_"), game.head.join(", ").replace(' ', "_"));
    }
    let eol = if base.contains("\r\n") { "\r\n" } else { "\n" };
    let mut lines: Vec<String> = base.lines().map(|l| l.trim_end_matches('\r').to_string()).collect();
    let mut merged = game.clone();
    for row in &pack.rows {
        let key = pack.cell(row, table.key()).to_string();
        let below = merged.find(&key).cloned();
        let mut cells = below.as_ref().map_or_else(|| vec![String::new(); merged.head.len()], |b| b.cells.clone());
        for (name, cell) in pack.head.iter().zip(&row.cells) {
            // The base's own casing of a name stands: a pack's `eggstargalaxy` is the stage EggStarGalaxy.
            if !cell.is_empty() && !(below.is_some() && *name == table.key()) {
                let at = merged.column(name).expect("a column of the base");
                cells[at] = cell.clone();
            }
        }
        let at = format!("{label} line {} ({key})", row.line);
        let combined = Row { line: below.as_ref().map_or(0, |b| b.line), cells };
        match table {
            Table::Stages => check_stage(&merged, &combined, &at)?,
            Table::Effects => check_effect(&merged, &combined, &at, true)?,
        }
        let text = combined.cells.join("\t");
        match below {
            Some(b) => {
                lines[b.line - 1] = text;
                let place = merged.rows.iter().position(|r| r.line == b.line).expect("its row");
                merged.rows[place] = combined;
            }
            None => {
                lines.push(text);
                let line = lines.len();
                merged.rows.push(Row { line, ..combined });
            }
        }
    }
    let mut out = lines.join(eol);
    out.push_str(eol);
    // What is written is a table the same parser reads whole.
    parse(table, &out, &format!("the merged {}", table.path()), false)?;
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::super::{place_rt_tables, store, Stats, ALIGN};
    use super::*;
    use std::fs::File;
    use std::io::Write;

    const STAGE_HEAD: &str =
        "stage\tsun\tsun gain\tsun size\tambient gain\tsky gain\tair\twater clear\twave scale\tshadow sets\tnote\n";

    /// What a table is refused for, as its words say it.
    fn refused(table: Table, text: &str, partial: bool) -> String {
        format!("{:#}", parse(table, text, "NebulaData/Rt.tsv", partial).unwrap_err())
    }

    /// The shipped tables pass the parsers a pack's do, and each holds what it is said to.
    #[test]
    fn the_shipped_tables_pass_their_parsers() {
        let stages = parse(Table::Stages, STAGES, "rt_stages.tsv", false).unwrap();
        assert_eq!(stages.rows.len(), 48, "the stages of data/rt_stages.tsv: every stage the game loads");
        assert!(
            stages.find("PhantomGalaxy").is_some_and(|r| stages.cell(r, "sun") == "auto"),
            "Ghostly lit by the moon its sky shows (owner 12-09)"
        );
        for row in &stages.rows {
            let gains = [stages.cell(row, "sun gain"), stages.cell(row, "ambient gain"), stages.cell(row, "sky gain")];
            let is = |stage: &str| stages.find(stage).is_some_and(|r| std::ptr::eq(r, row));
            let want = if is("PeachCastleGardenGalaxy") {
                ["0.42", "1", "0.55"]
            } else if is("LibraryRoom") {
                ["1", "1", "0.25"]
            } else {
                ["1", "1", "1"]
            };
            assert_eq!(gains, want, "one sky and one sun for every stage but Star Festival's night and the library's fireside, the owner's own");
        }
        assert!(stages.find("EggStarGalaxy").is_some_and(|r| stages.cell(r, "sky gain") == "1" && stages.cell(r, "air") == "0"));
        assert!(stages.find("libraryroom").is_some_and(|r| stages.cell(r, "sun") == "none"));
        assert!(stages.find("OceanRingGalaxy").is_some_and(|r| stages.cell(r, "sun") == "0.002 0.819 0.574"));
        assert!(stages.find("SandClockGalaxy").is_some_and(|r| stages.cell(r, "air") == "0.0000015" && stages.cell(r, "air colour") == "1 0.78 0.45"), "thin golden dust");
        assert!(stages.find("PhantomGalaxy").is_some_and(|r| stages.cell(r, "air") == "0"));
        assert!(stages.rows.iter().all(|r| !stages.cell(r, "air colour").is_empty()), "every stage's air colour given");
        assert!(stages.find("HeavenlyBeachGalaxy").is_some_and(|r| stages.cell(r, "wave scale") == "0.45"));
        let effects = parse(Table::Effects, EFFECTS, "rt_effects.tsv", false).unwrap();
        assert_eq!(effects.rows.len(), 3327, "the effects of data/rt_effects.tsv");
        assert!(effects.rows.iter().all(|r| !effects.cell(r, "class").is_empty() && !effects.cell(r, "behaviour").is_empty()));
        // Every class and behaviour word the table lists is used by a row (a word nothing uses is a typo of the list), but
        // "not added to the picture": a pack's word, the game's table leaves no effect out (AAA 12-10).
        for word in EFFECT_CLASSES.iter().filter(|w| **w != "not added to the picture") {
            assert!(effects.rows.iter().any(|r| effects.cell(r, "class") == *word), "{word}");
        }
        for word in EFFECT_BEHAVIOURS {
            assert!(effects.rows.iter().any(|r| effects.cell(r, "behaviour") == word), "{word}");
        }
        let flash = effects.find("2pglowactiveloop00").unwrap();
        assert_eq!((effects.cell(flash, "class"), effects.cell(flash, "luminance"), effects.cell(flash, "behaviour")), ("glow or lamp", "300", "steady"));
    }

    /// Each effect whose light its owner gives (particles_substances.tsv, the surface census's C-12) says so in the
    /// renderer's table too, the same owners: the renderer adds no lamp for it on them.
    #[test]
    fn an_owned_effect_says_its_owner_to_the_renderer() {
        let substances = crate::cook::materials_table::shipped().unwrap().particles;
        let effects = parse(Table::Effects, EFFECTS, "rt_effects.tsv", false).unwrap();
        for p in substances.iter() {
            if let Some(row) = effects.find(&p.effect) {
                assert_eq!(effects.cell(row, "owner"), p.owners.join(" "), "{}", p.effect);
            } else {
                assert!(p.owners.is_empty(), "{}: owned, and no row of RtEffects.tsv", p.effect);
            }
        }
        let owned = effects.rows.iter().filter(|r| !effects.cell(r, "owner").is_empty()).count();
        assert_eq!(owned, substances.iter().filter(|p| !p.owners.is_empty()).count());
    }

    /// The pak's copy is the shipped table byte for byte, its lines ended by `\n` whatever the checkout's were.
    #[test]
    fn the_pak_copy_is_the_shipped_text() {
        for table in [Table::Stages, Table::Effects] {
            let bytes = table.shipped_bytes().unwrap();
            assert_eq!(bytes, table.shipped().replace("\r\n", "\n").into_bytes());
            assert!(!bytes.contains(&b'\r') && bytes.ends_with(b"\n"));
        }
        assert_eq!(Table::Stages.path(), "NebulaData/RtStages.tsv");
        assert_eq!(Table::Effects.path(), "NebulaData/RtEffects.tsv");
    }

    /// A table of the cooker's with a fault is not cooked: the cook says its file and line.
    #[test]
    fn a_shipped_table_with_a_fault_is_not_cooked() {
        for bad in ["1 1", "1 1 1 1", "1 2 1", "1 -0.1 1", "golden", "1  1 1"] {
            let got = format!("{:#}", Table::Stages.checked_bytes(&format!("stage\tair colour\nA\t{bad}\n")).unwrap_err());
            assert!(got.contains("air_colour") && got.contains("is not three numbers from 0 to 1"), "{bad}: {got}");
        }
        assert!(Table::Stages.checked_bytes("stage\tair colour\nA\t1 0.8 0.55\n").is_ok());
        let got = format!("{:#}", Table::Stages.checked_bytes("stage\tair\nA\t7\n").unwrap_err());
        assert!(got.starts_with("the cooker's data for RtStages.tsv line 2 (A): air \"7\""), "{got}");
        let got = format!("{:#}", Table::Effects.checked_bytes("effect\tluminance\nA\t7\nA\t8\n").unwrap_err());
        assert!(got.starts_with("the cooker's data for RtEffects.tsv line 3 (A): the effect is already a row of line 2"), "{got}");
        assert_eq!(Table::Effects.checked_bytes("effect\tluminance\r\nA\t7\r\n").unwrap(), b"effect\tluminance\nA\t7\n");
    }

    /// Both tables are written into a store at their paths, as the renderer finds them, and read back whole.
    #[test]
    fn the_store_holds_both_tables_byte_for_byte() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("game.pak");
        let mut pak = File::create(&path).unwrap();
        pak.write_all(&vec![0u8; store::HEADER as usize]).unwrap();
        let mut at = store::HEADER.div_ceil(ALIGN) * ALIGN;
        let placed = place_rt_tables(&mut pak, &mut at, &mut Stats::default()).unwrap();
        store::write_index(&mut pak, at, &placed, b"RMGE01\0\0").unwrap();
        drop(pak);
        assert_eq!(store::read_file(&path, "NebulaData/RtStages.tsv").unwrap(), STAGES.replace("\r\n", "\n").into_bytes());
        assert_eq!(store::read_file(&path, "NebulaData/RtEffects.tsv").unwrap(), EFFECTS.replace("\r\n", "\n").into_bytes());
        assert_eq!(store::read_file(&path, "nebuladata/rtstages.tsv").unwrap().len(), STAGES.replace("\r\n", "\n").len(), "found in any case");
    }

    /// Each rule of the stage parser, by its refusal naming the file and line (and the stage).
    #[test]
    fn a_stage_table_with_a_fault_is_refused_naming_its_file_and_line() {
        let head = format!("# a note\n{STAGE_HEAD}");
        let row = |cells: &str| format!("{head}{cells}\n");
        let cases: Vec<(String, &str)> = vec![
            ("stage\tglow\nA\t1\n".into(), "NebulaData/Rt.tsv line 1: the column \"glow\" is not one of stage, sun, sun_gain"),
            ("sun\tair\nnone\t0\n".into(), "NebulaData/Rt.tsv line 1: no stage column"),
            ("stage\tsun_gain\tsun gain\nA\n".into(), "NebulaData/Rt.tsv line 1: the column \"sun gain\" is given twice"),
            (row("\tnone"), "NebulaData/Rt.tsv line 3: a row needs its stage"),
            (format!("{head}A\tnone\nB\nA\tkey\n"), "NebulaData/Rt.tsv line 5 (A): the stage is already a row of line 3"),
            (format!("{head}EggStarGalaxy\tnone\neggstargalaxy\tkey\n"), "NebulaData/Rt.tsv line 4 (eggstargalaxy): the stage is already a row of line 3"),
            ("stage\tsun\nA\tnone\tx\n".into(), "NebulaData/Rt.tsv line 2: the row has 3 cells, the header 2 columns"),
            (row("A\tmoon"), "NebulaData/Rt.tsv line 3 (A): sun \"moon\" is not one of auto, object, key, none or three numbers"),
            (row("A\t0 1"), "NebulaData/Rt.tsv line 3 (A): sun \"0 1\" is not one of"),
            (row("A\t0 0 0"), "NebulaData/Rt.tsv line 3 (A): sun \"0 0 0\" is not one of"),
            (row("A\t0 x 1"), "NebulaData/Rt.tsv line 3 (A): sun \"0 x 1\" is not one of"),
            (row("A\t\t5"), "NebulaData/Rt.tsv line 3 (A): sun_gain \"5\" is not a number from 0 to 4"),
            (row("A\t\t-1"), "sun_gain \"-1\" is not a number from 0 to 4"),
            (row("A\t\t\t0.3"), "NebulaData/Rt.tsv line 3 (A): sun_size \"0.3\" is not a number from 0 to 0.2"),
            (row("A\t\t\t\t4.5"), "NebulaData/Rt.tsv line 3 (A): ambient_gain \"4.5\" is not a number from 0 to 4"),
            (row("A\t\t\t-0.1"), "sun_size \"-0.1\" is not a number from 0 to 0.2"),
            (row("A\t\t\t\t-1"), "ambient_gain \"-1\" is not a number from 0 to 4"),
            (row("A\t\t\t\t\t4.5"), "sky_gain \"4.5\" is not a number from 0 to 4"),
            (row("A\t\t\t\t\t\t-0.001"), "air \"-0.001\" is not a number from 0 to 0.01"),
            (row("A\t\t\t\t\t\t\t200000"), "water_clear \"200000\" is not a number from 1 to 100000"),
            (row("A\t\t\t\t\t-0.5"), "NebulaData/Rt.tsv line 3 (A): sky_gain \"-0.5\" is not a number from 0 to 4"),
            (row("A\t\t\t\t\t\t0.02"), "NebulaData/Rt.tsv line 3 (A): air \"0.02\" is not a number from 0 to 0.01"),
            (row("A\t\t\t\t\t\t\t0.5"), "NebulaData/Rt.tsv line 3 (A): water_clear \"0.5\" is not a number from 1 to 100000"),
            (row("A\t\t\t\t\t\t\tclear"), "NebulaData/Rt.tsv line 3 (A): water_clear \"clear\" is not a number"),
            (row("A\t\t\t\t\t\t\tNaN"), "water_clear \"NaN\" is not a number"),
            (row("A\t\t\t\t\t\t\t\t0"), "NebulaData/Rt.tsv line 3 (A): wave_scale \"0\" is not a number from 0.01 to 1"),
            (row("A\t\t\t\t\t\t\t\t\tyes"), "NebulaData/Rt.tsv line 3 (A): shadow_sets \"yes\" is not keep or empty"),
            ("stage\twater hue\tsky hue\nA\t1.5\t\n".into(), "NebulaData/Rt.tsv line 2 (A): water_hue \"1.5\" is not a number from 0 to 1"),
            ("stage\twater hue\tsky hue\nA\t\t-1\n".into(), "NebulaData/Rt.tsv line 2 (A): sky_hue \"-1\" is not a number from 0 to 1"),
            ("# only a note\n".into(), "NebulaData/Rt.tsv: no header row"),
        ];
        for (text, said) in cases {
            let got = refused(Table::Stages, &text, false);
            assert!(got.contains(said), "{text:?}\n  said {got:?}\n  wanted {said:?}");
        }
        // The words and numbers that are good: any case, the direction not unit length, a BOM and CRLF.
        let good = format!("\u{feff}{head}A\tKEY\n").replace('\n', "\r\n");
        assert!(parse(Table::Stages, &good, "x", false).is_ok());
        for cells in ["B\t0 0.5 -1\t4\t0.2\t0\t4\t0.01\t100000\t0.45\tKeep\tn", "B\tObject\t0\t0\t0\t0\t0\t1\t1", "B\tAUTO", "B"] {
            assert!(parse(Table::Stages, &format!("{head}{cells}\n"), "x", false).is_ok(), "{cells}");
        }
    }

    /// No bubble of the game is left unclassed: an effect made of bubbles (particles_substances.tsv, which names every
    /// effect of the game) or named for one (Bubble, or the Japanese Awa and Shabon) has a row in rt_effects.tsv that
    /// says whether the tracer draws it as a sphere (bubble, film) or as the game's sprite (flat).
    #[test]
    fn every_effect_named_for_a_bubble_has_its_shape() {
        let table = |text: &'static str| text.lines().filter(|l| !l.is_empty() && !l.starts_with('#')).map(|l| l.split('\t').collect::<Vec<_>>());
        let mut rows = table(include_str!("../../data/rt_effects.tsv"));
        let head = rows.next().expect("a header");
        let column = |want: &str| head.iter().position(|c| *c == want).unwrap();
        let (name, shape) = (column("effect"), column("shape"));
        let classed: std::collections::HashSet<&str> = rows.filter(|row| row.get(shape).is_some_and(|s| !s.is_empty())).map(|row| row[name]).collect();
        let unclassed: Vec<&str> = table(include_str!("../../data/particles_substances.tsv"))
            .skip(1)
            .filter(|row| {
                let n = row[0];
                row.get(1) == Some(&"bubbles") || n.contains("Bubble") || n.contains("Shabon") || (n.contains("Awa") && !n.contains("Away"))
            })
            .map(|row| row[0])
            .filter(|n| !classed.contains(n))
            .collect();
        assert!(unclassed.is_empty(), "bubble effects with no shape: {}", unclassed.join(", "));
    }

    /// Each rule of the effect parser. A pack's table (`partial`) may leave a luminance out; a whole table may not.
    #[test]
    fn an_effect_table_with_a_fault_is_refused_naming_its_file_and_line() {
        let head = "# lights\neffect\tclass\tluminance\tbehaviour\n";
        let cases: Vec<(String, &str)> = vec![
            ("effect\tcolour\tluminance\nA\tred\t1\n".into(), "NebulaData/Rt.tsv line 1: the column \"colour\" is not one of effect, class, luminance, behaviour"),
            ("effect\tclass\nA\twater\n".into(), "NebulaData/Rt.tsv line 1: no luminance column"),
            ("class\tluminance\nwater\t1\n".into(), "NebulaData/Rt.tsv line 1: no effect column"),
            (format!("{head}\twater\t1\n"), "NebulaData/Rt.tsv line 3: a row needs its effect"),
            (format!("{head}Spark\twater\t1\nSPARK\twater\t2\n"), "NebulaData/Rt.tsv line 4 (SPARK): the effect is already a row of line 3"),
            (format!("{head}Spark\tsparkle\t1\n"), "NebulaData/Rt.tsv line 3 (Spark): class \"sparkle\" is not one of beam or laser; cannon flash"),
            (format!("{head}Spark\twater\t1\tfast\n"), "NebulaData/Rt.tsv line 3 (Spark): behaviour \"fast\" is not one of steady, flicker, pulse, flash, streak, own"),
            (format!("{head}Spark\twater\t-1\n"), "NebulaData/Rt.tsv line 3 (Spark): luminance \"-1\" is not a number from 0 to 100000"),
            (format!("{head}Spark\twater\t100001\n"), "NebulaData/Rt.tsv line 3 (Spark): luminance \"100001\" is not a number from 0 to 100000"),
            (format!("{head}Spark\twater\tbright\n"), "NebulaData/Rt.tsv line 3 (Spark): luminance \"bright\" is not a number"),
            (format!("{head}Spark\twater\n"), "NebulaData/Rt.tsv line 3 (Spark): a row needs a luminance"),
        ];
        for (text, said) in cases {
            let got = refused(Table::Effects, &text, false);
            assert!(got.contains(said), "{text:?}\n  said {got:?}\n  wanted {said:?}");
        }
        // A pack's table alone may leave a luminance (or a class, or a behaviour) empty; a number out of range still not.
        assert!(parse(Table::Effects, &format!("{head}Spark\twater\n"), "x", true).is_ok());
        assert!(parse(Table::Effects, &format!("{head}Spark\t\t\tPULSE\nSpark2\tWATER\t0\t\n"), "x", true).is_ok());
        assert!(refused(Table::Effects, &format!("{head}Spark\twater\t-1\n"), true).contains("luminance \"-1\""));
        assert!(refused(Table::Effects, "# none\n", true).contains("no header row"));
    }

    const GAME_STAGES: &str = "# stages\nstage\tsun\tsun gain\tair\twater clear\tnote\nA\tnone\t\t\t\ta closed room\nB\t\t2\t0.000001\t\tair: a day sky\nC\t\t\t\t500\tmurky\n";
    const GAME_EFFECTS: &str = "# lights\neffect\tclass\tluminance\tbehaviour\nSparkA\tstar sparkle\t40\tflicker\nSparkB\twater\t0\tsteady\nSparkC\tfire or lava\t900\tpulse\n";

    fn merged(table: Table, game: &str, packs: &[&str]) -> String {
        let mut text = game.to_string();
        for (n, pack) in packs.iter().enumerate() {
            text = merge(table, &text, pack, &format!("Pack{n}/NebulaData/Rt.tsv")).unwrap();
        }
        text
    }

    /// A pack's row changes a stage's water clearness and an effect's luminance, cell by cell; an empty cell keeps the
    /// value below; every other line stays as it was.
    #[test]
    fn a_packs_rows_stand_over_the_games_cell_by_cell() {
        let stages = merged(Table::Stages, GAME_STAGES, &["stage\twater clear\nB\t900\nC\t\n"]);
        assert_eq!(stages, GAME_STAGES.replace("B\t\t2\t0.000001\t\tair: a day sky", "B\t\t2\t0.000001\t900\tair: a day sky"), "C's empty cell keeps 500");
        let effects = merged(Table::Effects, GAME_EFFECTS, &["effect\tluminance\nSparkC\t450\nSparkB\t\n"]);
        assert_eq!(effects, GAME_EFFECTS.replace("SparkC\tfire or lava\t900\tpulse", "SparkC\tfire or lava\t450\tpulse"));
        // A cell the pack gives replaces a cell the game gave, a column the pack names in another order too.
        let stages = merged(Table::Stages, GAME_STAGES, &["note\tsun\tstage\nsunk\tobject\tA\n"]);
        assert!(stages.contains("\nA\tobject\t\t\t\tsunk\n"), "{stages}");
        let effects = merged(Table::Effects, GAME_EFFECTS, &["behaviour\tclass\teffect\nown\tglow or lamp\tSparkA\n"]);
        assert!(effects.contains("\nSparkA\tglow or lamp\t40\town\n"), "{effects}");
    }

    /// The later layer decides, over an earlier layer's, over the game's; an empty cell of the later layer keeps the
    /// earlier layer's value.
    #[test]
    fn a_later_layer_stands_over_an_earlier_one() {
        let (one, two) = ("stage\twater clear\tair\nB\t900\t0.005\n", "stage\twater clear\nB\t1200\n");
        let stages = merged(Table::Stages, GAME_STAGES, &[one, two]);
        assert!(stages.contains("\nB\t\t2\t0.005\t1200\tair: a day sky\n"), "{stages}");
        let stages = merged(Table::Stages, GAME_STAGES, &[two, one]);
        assert!(stages.contains("\nB\t\t2\t0.005\t900\tair: a day sky\n"), "{stages}");
        let (one, two) = ("effect\tluminance\nSparkA\t10\n", "effect\tluminance\nSparkA\t20\n");
        assert!(merged(Table::Effects, GAME_EFFECTS, &[one, two]).contains("SparkA\tstar sparkle\t20\tflicker"));
        assert!(merged(Table::Effects, GAME_EFFECTS, &[two, one]).contains("SparkA\tstar sparkle\t10\tflicker"));
    }

    /// A row of a stage or effect the game lacks is added after the game's rows; a name in another case is the game's row.
    #[test]
    fn a_packs_new_rows_are_added_and_its_names_match_in_any_case() {
        let stages = merged(Table::Stages, GAME_STAGES, &["stage\tsun\tair\nMyGalaxy\tkey\t0.000002\nb\t\t0.001\n"]);
        assert_eq!(stages, "# stages\nstage\tsun\tsun gain\tair\twater clear\tnote\nA\tnone\t\t\t\ta closed room\nB\t\t2\t0.001\t\tair: a day sky\nC\t\t\t\t500\tmurky\nMyGalaxy\tkey\t\t0.000002\t\t\n");
        let effects = merged(Table::Effects, GAME_EFFECTS, &["effect\tclass\tluminance\nMySpark\tbeam or laser\t75\nSPARKB\t\t5\n"]);
        assert!(effects.ends_with("SparkC\tfire or lava\t900\tpulse\nMySpark\tbeam or laser\t75\t\n"), "{effects}");
        assert!(effects.contains("\nSparkB\twater\t5\tsteady\n"), "{effects}");
    }

    /// A pack's table with a fault is refused whole, naming its file and the line of its row.
    #[test]
    fn a_packs_table_with_a_fault_is_refused_naming_its_file_and_line() {
        let said = |table: Table, game: &str, pack: &str| format!("{:#}", merge(table, game, pack, "NebulaData/RtStages.tsv").unwrap_err());
        // A row of its own: out of range, a word not one of the table's.
        let got = said(Table::Stages, GAME_STAGES, "# mine\nstage\tair\nA\t0.001\nB\t0.5\n");
        assert!(got.starts_with("NebulaData/RtStages.tsv line 4 (B): air \"0.5\" is not a number from 0 to 0.01"), "{got}");
        let got = said(Table::Effects, GAME_EFFECTS, "effect\tbehaviour\nSparkA\tblink\n");
        assert!(got.contains("NebulaData/RtStages.tsv line 2 (SparkA): behaviour \"blink\""), "{got}");
        // A column the game's table does not have.
        let got = said(Table::Stages, GAME_STAGES, "stage\twater clear\tdust\nA\t5\t1\n");
        assert!(got.contains("NebulaData/RtStages.tsv line 1: the column \"dust\" is not one of"), "{got}");
        let got = said(Table::Stages, "stage\tair\nA\t0.001\n", "stage\twater clear\nA\t5\n");
        assert!(got.contains("NebulaData/RtStages.tsv: the column \"water_clear\" is not one of the game's table"), "{got}");
        // A pack made before the exposure columns went still merges: they are left out.
        let stages = merged(Table::Stages, "stage\tair\nA\t0\n", &["stage\texposure low\tair\texposure_high\nA\t40\t0.001\t150\n"]);
        assert_eq!(stages, "stage\tair\nA\t0.001\n");
        // The row as it comes to be with the game's cells: a new effect without a luminance is no light.
        let got = said(Table::Effects, GAME_EFFECTS, "effect\tclass\nMySpark\twater\n");
        assert!(got.starts_with("NebulaData/RtStages.tsv line 2 (MySpark): a row needs a luminance"), "{got}");
        // The game's own table is read as the shipped one is.
        let got = said(Table::Stages, "stage\tair\nA\t7\n", "stage\tair\nA\t0.001\n");
        assert!(got.contains("the game's NebulaData/RtStages.tsv line 2 (A): air \"7\""), "{got}");
    }

    /// The game's line endings stay: a table of CRLF lines is merged into CRLF lines.
    #[test]
    fn a_merge_keeps_the_games_line_endings() {
        let game = GAME_EFFECTS.replace('\n', "\r\n");
        let out = merged(Table::Effects, &game, &["effect\tluminance\nSparkA\t41\nNew\t3\n"]);
        assert_eq!(out.matches('\n').count(), out.matches("\r\n").count());
        assert!(out.contains("SparkA\tstar sparkle\t41\tflicker\r\n") && out.ends_with("New\t\t3\t\r\n"), "{out:?}");
    }

    /// A pack's rows laid over the shipped tables give tables the parsers read whole.
    /// A flame's or lamp's light is its bright core's hue, pale: no fire ball, candle or flame row is a saturated colour,
    /// and a fire bar's ball is faint.
    #[test]
    fn a_flames_light_is_pale() {
        let table = include_str!("../../data/rt_glow.tsv");
        let mut seen = 0;
        for line in table.lines().filter(|l| !l.starts_with('#')) {
            let cells: Vec<&str> = line.split('\t').collect();
            let flame = ["fire", "flame", "candle"].iter().any(|w| cells[0].contains(w)) && !cells[0].contains("lava");
            let colour: Vec<f32> = cells.get(1).map_or(Vec::new(), |c| c.split(' ').filter_map(|v| v.parse().ok()).collect());
            if !flame || colour.len() != 3 {
                continue;
            }
            let (most, least) = (colour.iter().copied().fold(0.0f32, f32::max), colour.iter().copied().fold(f32::MAX, f32::min));
            assert!(least >= 0.45 * most, "{}: a saturated light {:?}", cells[0], colour);
            if cells[0].starts_with("firebar") {
                assert!(cells[2].parse::<f32>().is_ok_and(|cd| cd <= 40.0), "{}: a fire bar's ball is faint", cells[0]);
            }
            seen += 1;
        }
        assert!(seen >= 15, "the flame rows were not read: {seen}");
    }

    /// The Gateway planets' shell is gold and their band keeps its drawn brown: as brass both mirrored the sky ivory.
    #[test]
    fn the_gateway_planets_keep_their_gold() {
        let table = include_str!("../../data/materials.tsv");
        let row = |signature: &str| -> Vec<&str> { table.lines().find(|l| l.starts_with(signature)).map_or(Vec::new(), |l| l.split('\t').collect()) };
        assert_eq!(row("5e323eb5af0e3810").get(2), Some(&"gold"), "the shell's substance");
        assert!(row("4130fea5bd81c675").get(3).is_some_and(|set| set.contains("f0=art")), "the band mirrors its own drawn colour");
    }

    /// Both kinds of ? block give a mild light of their own colour: unlit in the game, one was a dim brown block with a
    /// purple ? wherever the traced sun did not reach it.
    #[test]
    fn the_question_blocks_show_their_yellow_in_shade() {
        let table = include_str!("../../data/rt_glow.tsv");
        for name in ["itemblock", "coinblock"] {
            let row: Vec<&str> = table.lines().find(|l| l.split('\t').next() == Some(name)).map_or(Vec::new(), |l| l.split('\t').collect());
            assert!(row.get(1) == Some(&"own") && row.get(2).and_then(|v| v.trim().parse::<f32>().ok()).is_some_and(|v| v >= 20.0), "{name}: {row:?}");
        }
    }

    /// The electric fence is the light: its posts are golden balls, bare polished gold that mirrors what stands about it. Their
    /// only picture is a chrome ball with a sky and a ground painted in it; as a glowing thing a post showed that picture.
    #[test]
    fn a_fence_post_is_gold_and_mirrors() {
        let table = include_str!("../../data/materials.tsv");
        let line = table.lines().find(|l| l.ends_with("electricrailpoint/BiribiriMat_v")).unwrap_or("");
        let cells: Vec<&str> = line.split('\t').collect();
        let rough = line.split("rough=").nth(1).and_then(|v| v.split(['\t', ' ']).next()).and_then(|v| v.parse::<f32>().ok());
        assert!(cells.get(2) == Some(&"gold") && !line.contains("emission=") && rough.is_some_and(|v| v <= 0.1), "{line}");
    }

    /// Bowser's plates' coin is gold as every coin is: gold keeps its mirror whatever light it gives, a paint that glows does not.
    #[test]
    fn the_plates_coin_is_gold() {
        let table = include_str!("../../data/materials.tsv");
        let is_gold = |l: &str| l.split('\t').nth(1) == Some("koopaplatecoin/MetalMat_v") && l.split('\t').nth(2) == Some("gold");
        assert_eq!(table.lines().filter(|l| is_gold(l)).count(), 1);
    }

    /// The lid and the bolts of Space Junk's glass pipe are bare metal of their own colour: as varnished wood they mirrored a blur.
    #[test]
    fn the_glass_pipes_lid_is_metal_and_mirrors() {
        let table = include_str!("../../data/materials.tsv");
        for name in ["stardustrollingstepa/lambert13_v", "stardustrollingstepa/Madara_v"] {
            let cells: Vec<&str> = table.lines().map(|l| l.split('\t').collect::<Vec<_>>()).find(|c| c.get(1) == Some(&name)).unwrap_or_default();
            let set = cells.get(3).copied().unwrap_or_default();
            let rough = set.split("rough=").nth(1).and_then(|v| v.split(' ').next()).and_then(|v| v.parse::<f32>().ok());
            assert!(cells.get(2) == Some(&"steel") && set.contains("f0=art") && rough.is_some_and(|v| v <= 0.1), "{name}: {cells:?}");
        }
    }

    /// Dreadnought's beam cube is a turquoise box: by its pale cyan art under the traced light it was a grey-green one.
    #[test]
    fn the_beam_cube_is_turquoise() {
        let table = include_str!("../../data/materials.tsv");
        for planet in ["eyebeamercubeplanet/Gutter_v(4)", "eyebeamercubeplanetlow/Gutter_v(4)"] {
            let line = table.lines().find(|l| l.ends_with(planet)).unwrap_or("");
            let paint = line.split("albedo=").nth(1).and_then(|v| v.split(['\t', ' ']).next()).unwrap_or("");
            let paint: Vec<f32> = paint.split(',').filter_map(|v| v.parse().ok()).collect();
            assert!(paint.len() == 3 && paint[1] > 4.0 * paint[0] && paint[2] > 4.0 * paint[0] && paint[1] >= 0.5, "{planet}: {line}");
        }
    }

    /// The ? block's body is named for the fire bars' pivot but is the block: as bare gold it had no colour of its own, and
    /// under Buoy Base's blue sky one face read teal, the other olive.
    #[test]
    fn the_question_blocks_body_is_yellow_paint() {
        let table = include_str!("../../data/materials.tsv");
        let line = table.lines().find(|l| l.ends_with("coinblock/FireBarCore_Mat_v")).unwrap_or("");
        assert_eq!(line.split('\t').nth(2), Some("painted-metal"), "{line}");
    }

    #[test]
    fn each_stage_names_its_water() {
        assert_eq!(shipped_water("heavenlybeachgalaxy"), "lagoon");
        assert_eq!(shipped_water("SurfingLv2Galaxy"), "lagoon");
        assert_eq!(shipped_water("HoneyBeeKingdomGalaxy"), "fresh");
        assert_eq!(shipped_water("FactoryGalaxy"), "sea");
        assert_eq!(shipped_water("NoSuchGalaxy"), "sea");
        assert!(super::super::fluid_pack::sea_state("OceanRingGalaxy").0 < super::super::fluid_pack::sea_state("IceVolcanoGalaxy").0);
        let bad = parse(Table::Stages, "stage\twater\nA\tocean\n", "Rt.tsv", false).unwrap_err().to_string();
        assert!(bad.contains("water \"ocean\" is not one of sea, lagoon"), "{bad}");
    }

    #[test]
    fn the_shipped_tables_with_a_packs_rows_are_still_tables() {
        let stages = merge(Table::Stages, STAGES, "stage\twater clear\nSurfingLv1Galaxy\t900\n", "p").unwrap();
        let parsed = parse(Table::Stages, &stages, "m", false).unwrap();
        let row = parsed.find("SurfingLv1Galaxy").unwrap();
        assert_eq!((parsed.cell(row, "water clear"), parsed.cell(row, "air")), ("900", "0.0000015"));
        assert_eq!(stages.lines().count(), STAGES.lines().count());
        let effects = merge(Table::Effects, EFFECTS, "effect\tluminance\n2PGlowActiveLoop00\t450\n", "p").unwrap();
        let parsed = parse(Table::Effects, &effects, "m", false).unwrap();
        let row = parsed.find("2PGlowActiveLoop00").unwrap();
        assert_eq!((parsed.cell(row, "luminance"), parsed.cell(row, "class")), ("450", "glow or lamp"));
    }
}
