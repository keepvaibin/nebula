//! A mod pack's own ray-tracing tables: `merge/NebulaData/RtMaterials.tsv`, `RtWater.tsv` and `RtGlow.tsv`, the form of
//! the shipped data/rt_materials.tsv, rt_water.tsv and rt_glow.tsv (`RtStages.tsv` and `RtEffects.tsv` are checked here
//! too but laid over the pak's own copy of the shipped table instead: rt_data.rs merge). A pack's rows stand over the shipped rows for the
//! same model and material (and add rows for the pack's own models): a row of a pack decides, where several packs have
//! one the later layer (the plan's order, as for every file of a pack) decides, the shipped table last.
//!
//! The tables are read once, before the pack's models cook (overlay.rs write_overlay), by the readers of the shipped
//! tables (hit_record.rs ReviewTable, WaterTable, check_glow_table; debake.rs Overrides): one reader a table, so a
//! pack's row is checked as the shipped one is. A table with a fault is left out whole and refused, naming its file and
//! line (overlay.rs run_merges, which the check before a pack runs too).
//!
//! The tables of the cook in hand are held for the thread that cooks (a pack's cook is one thread, under the cook
//! lock), so a test that holds a pack's tables never changes what another test's cook reads, and a game's cook (its own
//! worker threads) never sees them.

use super::debake::{Overrides, Strength};
use super::hit_record::{check_glow_table, ReviewTable, WaterTable};
use super::rt_data::{self, Parsed};
use anyhow::Result;
use std::cell::RefCell;
use std::rc::Rc;

/// Which table a pack's file is.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    /// RtMaterials.tsv: data/rt_materials.tsv's columns, its `debake` column too.
    Materials,
    /// RtGlow.tsv: data/rt_glow.tsv.
    Glow,
    /// RtWater.tsv: data/rt_water.tsv.
    Water,
    /// RtStages.tsv: data/rt_stages.tsv.
    Stages,
    /// RtEffects.tsv: data/rt_effects.tsv.
    Effects,
}

/// The table a pack's `merge/` path is (any case), if it is one of these.
pub fn kind_of(path: &str) -> Option<Kind> {
    match path.trim_start_matches('/').to_ascii_lowercase().as_str() {
        "nebuladata/rtmaterials.tsv" => Some(Kind::Materials),
        "nebuladata/rtglow.tsv" => Some(Kind::Glow),
        "nebuladata/rtwater.tsv" => Some(Kind::Water),
        "nebuladata/rtstages.tsv" => Some(Kind::Stages),
        "nebuladata/rteffects.tsv" => Some(Kind::Effects),
        _ => None,
    }
}

/// The packs' tables, each kind's in the layers' order (the last is the highest layer).
#[derive(Default)]
pub struct PackTables {
    pub materials: Vec<ReviewTable>,
    pub debake: Vec<Overrides>,
    pub glow: Vec<String>,
    pub water: Vec<WaterTable>,
    pub stages: Vec<Parsed>,
    pub effects: Vec<Parsed>,
}

impl PackTables {
    /// A pack's table as its layer comes after the ones added before. `label` is the file as the pack names it (it
    /// begins the refusal: `NebulaData/RtWater.tsv line 3 ...`). A table with a fault adds nothing.
    pub fn add(&mut self, kind: Kind, label: &str, text: &str) -> Result<()> {
        let text = text.trim_start_matches('\u{feff}');
        match kind {
            Kind::Materials => {
                let review = ReviewTable::parse(text, label)?;
                let debake = Overrides::parse_in(text, label, false)?;
                self.materials.push(review);
                self.debake.push(debake);
            }
            Kind::Glow => {
                check_glow_table(text, label)?;
                self.glow.push(text.to_string());
            }
            Kind::Water => self.water.push(WaterTable::parse_in(text, label)?),
            Kind::Stages => self.stages.push(rt_data::parse(rt_data::Table::Stages, text, label, true)?),
            Kind::Effects => self.effects.push(rt_data::parse(rt_data::Table::Effects, text, label, true)?),
        }
        Ok(())
    }
}

thread_local! {
    static IN_USE: RefCell<Option<Rc<PackTables>>> = const { RefCell::new(None) };
}

/// The packs' tables are the cook's of this thread until this is dropped, then what was before them.
pub struct InUse {
    before: Option<Rc<PackTables>>,
}

pub fn scope(tables: PackTables) -> InUse {
    InUse { before: IN_USE.with(|held| held.replace(Some(Rc::new(tables)))) }
}

impl Drop for InUse {
    fn drop(&mut self) {
        IN_USE.with(|held| *held.borrow_mut() = self.before.take());
    }
}

/// The packs' tables of this thread's cook; None: the game's alone.
pub fn current() -> Option<Rc<PackTables>> {
    IN_USE.with(|held| held.borrow().clone())
}

/// A material's share of de-baking: the highest layer's row that gives one (a row with an empty `debake` cell gives
/// none), else the shipped table's, else auto; a character's held to rt_census::CHARACTER_DEBAKE_MOST whatever gives it.
pub fn debake_strength(stem: &str, material: &str) -> Strength {
    let given = current()
        .and_then(|packs| packs.debake.iter().rev().find_map(|table| table.row(stem, material)))
        .unwrap_or_else(|| Overrides::shipped().strength(stem, material));
    super::rt_census::character_debake(stem, material, given)
}

/// The packs' tables of a test: each layer a table of `kind`, the plan's order, the files named `Pack<n>/NebulaData/Rt.tsv`.
#[cfg(test)]
pub(super) fn test_scope(layers: &[(Kind, &str)]) -> InUse {
    let mut tables = PackTables::default();
    for (n, (kind, text)) in layers.iter().enumerate() {
        tables.add(*kind, &format!("Pack{n}/NebulaData/Rt.tsv"), text).unwrap();
    }
    scope(tables)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A scope puts the packs' tables on this thread alone, and gives back what was there.
    #[test]
    fn a_scope_holds_this_threads_tables_and_gives_back_what_was_before() {
        assert!(current().is_none());
        let mut one = PackTables::default();
        one.add(Kind::Water, "NebulaData/RtWater.tsv", "model\tmaterial\nplain\tWater\n").unwrap();
        let outer = scope(one);
        assert_eq!(current().unwrap().water.len(), 1);
        std::thread::spawn(|| assert!(current().is_none(), "another thread's cook never reads them")).join().unwrap();
        {
            let _inner = scope(PackTables::default());
            assert!(current().unwrap().water.is_empty());
        }
        assert_eq!(current().unwrap().water.len(), 1);
        drop(outer);
        assert!(current().is_none());
    }

    /// What a pack's table is refused for, as its file's name and line say it.
    fn refused(kind: Kind, text: &str) -> String {
        let mut tables = PackTables::default();
        let said = format!("{:#}", tables.add(kind, "NebulaData/Rt.tsv", text).unwrap_err());
        assert!(
            tables.materials.is_empty() && tables.debake.is_empty() && tables.glow.is_empty() && tables.water.is_empty() && tables.stages.is_empty() && tables.effects.is_empty(),
            "a refused table adds nothing"
        );
        said
    }

    /// A pack's rows are checked as the shipped tables' are: each fault is refused, naming the pack's file and the line
    /// (and the row, where a row has a fault).
    #[test]
    fn a_pack_table_with_a_fault_is_refused_naming_its_file_and_line() {
        use Kind::{Effects, Glow, Materials, Stages, Water};
        let head = "# a note\nmodel\tmaterial\tclass\temission\ttraced\tkind\tdebake\n";
        let cases: [(Kind, String, &str); 21] = [
            (Materials, "model\tmaterial\tsparkle\nkuribo\tbody\t1\n".into(), "NebulaData/Rt.tsv line 1: the column \"sparkle\""),
            (Materials, "model\tclass\nkuribo\tmetal\n".into(), "NebulaData/Rt.tsv line 1: no material column"),
            (Materials, "model\tmodel\tmaterial\n".into(), "NebulaData/Rt.tsv line 1: the column \"model\" is given twice"),
            (Materials, format!("{head}kuribo\tbody\tshiny\n"), "NebulaData/Rt.tsv line 3 (kuribo body): class \"shiny\" is not one of"),
            (Materials, format!("{head}\tbody\n"), "NebulaData/Rt.tsv line 3: a row needs a model and a material"),
            (Materials, format!("{head}kuribo\tbody\t\t1 2\n"), "NebulaData/Rt.tsv line 3 (kuribo body): emission \"1 2\" is not three numbers"),
            (Materials, format!("{head}kuribo\tbody\t\t\tshown\n"), "NebulaData/Rt.tsv line 3 (kuribo body): traced \"shown\" is not hidden"),
            (Materials, format!("{head}kuribo\tbody\t\t\t\tbronze\n"), "NebulaData/Rt.tsv line 3 (kuribo body): kind \"bronze\""),
            (Materials, format!("{head}kuribo\tbody\t\t\t\t\t1.5\n"), "NebulaData/Rt.tsv line 3: debake 1.5 is not between 0 and 1"),
            (Materials, format!("{head}ok\tbody\t\t\t\t\t0.5\nkuribo\tbody\t\t\t\t\tmuch\n"), "NebulaData/Rt.tsv line 4: debake \"much\" is not a number"),
            (Materials, "# only a note\n".into(), "NebulaData/Rt.tsv: no header row"),
            (Water, "model\tmaterial\tdepth\nsea\tWater\n".into(), "NebulaData/Rt.tsv line 1: the column \"depth\""),
            (Water, "model\tmaterial\twave_scale\nsea\tWater\t2\n".into(), "NebulaData/Rt.tsv line 2 (sea Water): wave_scale \"2\" is not a number from 0 to 1"),
            (Water, "model\tmaterial\ttwin_backface\nsea\tWater\t2\n".into(), "NebulaData/Rt.tsv line 2 (sea Water): twin_backface \"2\" is not 0 or 1"),
            (Glow, "# lamps\nlamp\town\n".into(), "NebulaData/Rt.tsv line 2: the row \"lamp\\town\" is not: model, colour or own, candela"),
            (Glow, "lamp\t1 2\t40\n".into(), "NebulaData/Rt.tsv line 1 (lamp): the colour \"1 2\" is not own or three numbers"),
            (Glow, "lamp\town\tmuch\n".into(), "NebulaData/Rt.tsv line 1 (lamp): the candela \"much\" is not a number"),
            (Stages, "stage\tair\nEggStarGalaxy\t0.5\n".into(), "NebulaData/Rt.tsv line 2 (EggStarGalaxy): air \"0.5\" is not a number from 0 to 0.01"),
            (Stages, "stage\tsun\nA\tnone\nA\tkey\n".into(), "NebulaData/Rt.tsv line 3 (A): the stage is already a row of line 2"),
            (Effects, "effect\tluminance\tbehaviour\nSpark\t5\tfast\n".into(), "NebulaData/Rt.tsv line 2 (Spark): behaviour \"fast\""),
            (Effects, "effect\tclass\nSpark\tsparkle\n".into(), "NebulaData/Rt.tsv line 2 (Spark): class \"sparkle\""),
        ];
        for (kind, text, said) in cases {
            let got = refused(kind, &text);
            assert!(got.contains(said), "{text:?}\n  said {got:?}\n  wanted {said:?}");
        }
    }

    /// The shipped tables are read by the same readers a pack's are.
    /// A pack's `auto` sets a material the shipped table fixes back to the default split; a pack's row matches the
    /// material whatever the case of its name; an empty cell leaves the shipped share.
    #[test]
    fn a_packs_auto_and_its_names_case_stand_over_the_shipped_share() {
        let (stem, material) = ("astrobasec", "floorline_v");
        assert_eq!(debake_strength(stem, material), Strength::Fixed(0.0), "the shipped table fixes it");
        let head = "model\tmaterial\tdebake\n";
        for (row, want) in [
            ("astrobasec\tfloorline_v\tauto\n", Strength::Auto),
            ("AstroBaseC\tFloorLine_V\tAUTO\n", Strength::Auto),
            ("astrobasec\tFLOORLINE_V\t0.7\n", Strength::Fixed(0.7)),
            ("astrobasec\tfloor*\t0.4\n", Strength::Fixed(0.4)),
            ("astrobasec\tfloorline_v\t\n", Strength::Fixed(0.0)),
        ] {
            let mut tables = PackTables::default();
            tables.add(Kind::Materials, "NebulaData/RtMaterials.tsv", &format!("{head}{row}")).unwrap();
            let _in_use = scope(tables);
            assert_eq!(debake_strength(stem, material), want, "{row}");
        }
        let mut tables = PackTables::default();
        assert!(tables.add(Kind::Materials, "NebulaData/RtMaterials.tsv", &format!("{head}astrobasec\tfloorline_v\tsome\n")).is_err());
    }

    #[test]
    fn the_shipped_tables_pass_the_readers_a_packs_do() {
        let mut tables = PackTables::default();
        tables.add(Kind::Materials, "rt_materials.tsv", include_str!("../../data/rt_materials.tsv")).unwrap();
        tables.add(Kind::Glow, "rt_glow.tsv", include_str!("../../data/rt_glow.tsv")).unwrap();
        tables.add(Kind::Water, "rt_water.tsv", include_str!("../../data/rt_water.tsv")).unwrap();
        tables.add(Kind::Stages, "rt_stages.tsv", include_str!("../../data/rt_stages.tsv")).unwrap();
        tables.add(Kind::Effects, "rt_effects.tsv", include_str!("../../data/rt_effects.tsv")).unwrap();
        assert!(!tables.debake[0].strength("astrobasec", "floorline_v").eq(&Strength::Auto), "its debake rows are read too");
    }

    /// The class names a row's `class` is refused with are the ones it is read with.
    #[test]
    fn the_refusals_class_list_is_the_classes() {
        for name in super::super::hit_record::CLASS_LIST.split(", ") {
            assert!(super::super::hit_record::Class::by_name(name).is_some(), "{name}");
        }
        assert_eq!(super::super::hit_record::CLASS_LIST.split(", ").count(), super::super::hit_record::CLASS_COUNT as usize);
    }

    #[test]
    fn a_pack_file_is_a_table_by_its_path_in_any_case() {
        assert_eq!(kind_of("NebulaData/RtMaterials.tsv"), Some(Kind::Materials));
        assert_eq!(kind_of("/nebuladata/RTGLOW.TSV"), Some(Kind::Glow));
        assert_eq!(kind_of("NebulaData/rtwater.tsv"), Some(Kind::Water));
        assert_eq!(kind_of("NebulaData/RtStages.tsv"), Some(Kind::Stages));
        assert_eq!(kind_of("nebuladata/RTEFFECTS.tsv"), Some(Kind::Effects));
        for other in ["NebulaData/RtStage.tsv", "Other/RtEffects.tsv", "Other/RtWater.tsv", "NebulaData/RtWater.tsv.json"] {
            assert_eq!(kind_of(other), None, "{other}");
        }
    }
}
