use super::*;

/// The faults of a table, each as its rule, line, column and phrase.
fn faults(kind: Kind, text: &str) -> Vec<(u16, u32, Option<u32>, &'static str)> {
    read(kind, text).err().unwrap_or_default().into_iter().map(|f| (f.code, f.line, f.column, f.why)).collect()
}

const MATERIALS_HEAD: &str = "signature\tonly\tsubstance\tset\n";
const SKY_HEAD: &str = "stage\trow\ttoward\tradius\tlight\tof\texposure\tsky\n";

// A table, its text, and the fault it must give: code, line, column, rule.
type FaultCase = (Kind, String, (u16, u32, Option<u32>, &'static str));

#[test]
fn each_fault_of_a_table_is_said_at_its_line_and_column() {
    let m = |row: &str| format!("# a note\n{MATERIALS_HEAD}{row}\n");
    let sky = |rows: &str| format!("{SKY_HEAD}A\tstage\t\t\t\tsky1\t50 120\n{rows}\n");
    let cases: [FaultCase; 41] = [
        (Kind::Materials, "# only a note\n".into(), (311, 1, None, "Rt.NoHeader")),
        (Kind::Materials, "only\tsparkle\n".into(), (311, 1, Some(6), "Rt.Column")),
        (Kind::Materials, "only\tsubstance\tonly\n".into(), (311, 1, Some(16), "Rt.ColumnTwice")),
        (Kind::Materials, "only\tset\n".into(), (311, 1, None, "Rt.NoColumn")),
        (Kind::Materials, m("\tkuribo\trock\t\tmore"), (311, 3, Some(15), "Rt.Cells")),
        (Kind::Materials, m("\tkuribo"), (311, 3, None, "Rt.NoName")),
        (Kind::Materials, m("\t\trock"), (311, 3, None, "Rt.NoName")),
        (Kind::Materials, m("\tkuribo\tkryptonite"), (311, 3, Some(9), "Rt.Value")),
        (Kind::Materials, m("12345\t\trock"), (311, 3, Some(1), "Rt.Value")),
        (Kind::Materials, m("\tkuribo\trock\trough=2"), (311, 3, Some(14), "Rt.Value")),
        (Kind::Materials, m("\tkuribo\trock\tshine=1"), (311, 3, Some(14), "Rt.Value")),
        (Kind::Materials, m("\tkuribo\trock\trough=nan"), (311, 3, Some(14), "Rt.Value")),
        (Kind::Materials, m("\tkuribo\trock\tproxy=ball"), (311, 3, Some(14), "Rt.Value")),
        (Kind::Materials, m("\tkuribo\trock\twet=all"), (311, 3, Some(14), "Rt.Value")),
        (Kind::Materials, m("\tkuribo\trock\tthrough=1,1"), (311, 3, Some(14), "Rt.Value")),
        (Kind::Materials, m("\tkuribo\trock\tdepth=-1"), (311, 3, Some(14), "Rt.Value")),
        (Kind::Materials, m("\tkuribo\trock\n\tKURIBO\tsand"), (311, 4, Some(9), "Rt.Again")),
        (Kind::Materials, m("\tkuribo\trock\talbedo=0,0,0"), (312, 3, Some(14), "Rt.Range")),
        (Kind::Materials, m("\tkuribo\trock\talbedo=0.95,0.5,0.5"), (312, 3, Some(14), "Rt.Range")),
        (Kind::Materials, m("\tkuribo\trock\temission=50"), (312, 3, Some(14), "Rt.Range")),
        (Kind::Materials, m("\tkuribo\tlamp\temission=50"), (312, 3, Some(14), "Rt.Range")),
        (Kind::Materials, m("\tkuribo\trock\tf0=0.5"), (312, 3, Some(14), "Rt.Range")),
        (Kind::Materials, m("\tkuribo\tgold\tf0=0.5,0.5,0.5"), (312, 3, Some(14), "Rt.Range")),
        (Kind::Materials, m("\tkuribo\tleaf\tf0=art"), (313, 3, Some(14), "Rt.Nature")),
        (Kind::Glow, "only\tcolour\tcandela\tspot\nlamp\town\t40\t30 20\n".into(), (311, 2, Some(13), "Rt.Value")),
        (Kind::Glow, "only\tcolour\tcandela\nlamp\town\t-40\n".into(), (311, 2, Some(10), "Rt.Value")),
        (Kind::Water, "stage\tbody\tfluid\nA\tPool\tlava\n".into(), (314, 2, Some(8), "Rt.NotWater")),
        (Kind::Water, "stage\tbody\twaves\nA\tPool\t1.5\n".into(), (311, 2, Some(8), "Rt.Value")),
        (Kind::Water, "stage\tbody\nA\tPool\na\tpool\n".into(), (311, 3, Some(1), "Rt.Again")),
        (Kind::Celestial, sky("A\tsun\t0 1 0\t1\t300 300 300\nA\tsky-sun\t0 0 1\t1\t300 300 300"), (315, 4, Some(3), "Rt.Suns")),
        (Kind::Celestial, sky("A\tsun\t0 2 0\t1\t300 300 300"), (315, 3, Some(7), "Rt.Toward")),
        (Kind::Celestial, sky("A\tsun\tup\t1\t300 300 300"), (315, 3, Some(7), "Rt.NoDirection")),
        (Kind::Celestial, sky("A\tsun\tmesh\t1\t300 300 300"), (315, 3, Some(7), "Rt.NoDirection")),
        (Kind::Celestial, sky("A\tsun\t0 1 0\t0\t300 300 300"), (311, 3, Some(13), "Rt.Value")),
        (Kind::Celestial, sky("A\tsun\t0 1 0\t1"), (311, 3, None, "Rt.Value")),
        (Kind::Celestial, sky("B\tsun\t0 1 0\t1\t300 300 300"), (311, 3, Some(1), "Rt.NoStage")),
        (Kind::Celestial, sky("A\tportal\t0 1 0\t1\t300 300 300"), (311, 3, Some(3), "Rt.Most")),
        (Kind::Celestial, sky("A\tsun\tmesh\t1\t300 300 300\tother/Sun"), (311, 3, Some(26), "Rt.Value")),
        (Kind::Celestial, sky("a\tstage\t\t\t\tsky1\t50 120"), (311, 3, Some(1), "Rt.Again")),
        (Kind::Celestial, format!("{SKY_HEAD}A\tstage\t\t\t\t\t120 50\n"), (311, 2, Some(13), "Rt.Value")),
        (Kind::Celestial, sky("A\tphase\t\t\t1 1 1\tnone"), (311, 3, Some(17), "Rt.Value")),
    ];
    for (kind, text, wanted) in cases {
        assert_eq!(faults(kind, &text), vec![wanted], "{text:?}");
    }
}

#[test]
fn every_fault_is_said_and_not_the_first_alone() {
    let text = format!("{MATERIALS_HEAD}\ta\trock\trough=2 albedo=0,0,0\n\tb\tnothing\n\tc\trock\n\td\tfur\tf0=art\n");
    let codes: Vec<(u16, u32)> = faults(Kind::Materials, &text).iter().map(|f| (f.0, f.1)).collect();
    assert_eq!(codes, [(311, 2), (312, 2), (311, 3), (313, 5)]);
    // A file made of faults says the first hundred.
    let many = format!("{MATERIALS_HEAD}{}", "\ta\tnothing\n".repeat(5000));
    assert_eq!(read(Kind::Materials, &many).unwrap_err().len(), FAULTS_MOST);
    assert_eq!(read_bytes(Kind::Glow, b"only\tcolour\tcandela\nl\xe4mp\town\t1\n").unwrap_err()[0].line, 2);
}

#[test]
fn a_right_table_reads_whole() {
    let text = "\u{feff}# the mod's\r\nSignature\tONLY\tsubstance\tset\tseen_on\r\n\r\n0123456789abcdef\t\tgold\tf0=art rough=0.2 proxy=tube\r\n\tkuribo/Body_v\tfur\talbedo=0.02,0.3,0.1\r\n\tlamp\tlamp\temission=500\r\n";
    let table = read(Kind::Materials, text).unwrap();
    assert_eq!(table.rows.len(), 3);
    assert!(table.old.is_empty());
    assert_eq!((table.rows[1].line, table.rows[1].text("only"), table.rows[1].text("seen on")), (5, "kuribo/Body_v", ""));
    let sky = format!(
        "{SKY_HEAD}A\tstage\t\t\t\tsky1 sky2\t50 120\t100\nA\tsun\tmesh\t1\t314 305 290\tsky2/Sun_v\nA\tmoon\t0 0.6 0.8\t2\t1 1 1\nA\tphase\t\t\t1 0.5 0.5\t1\nB\tinterior\t\t\t\t\t20 60\nB\tportal\t0 -1 0\t30\t50 50 50\n"
    );
    let table = read(Kind::Celestial, &sky).unwrap();
    assert_eq!(table.rows[1].numbers("light"), Some(vec![314.0, 305.0, 290.0]));
    assert_eq!(table.rows[1].numbers("toward"), None, "the cook reads the place of the painted sun");
}

#[test]
fn every_substance_is_there_once_and_gives_what_light_it_may() {
    let mut names: Vec<&str> = SUBSTANCES.iter().map(|s| s.0).collect();
    names.sort_unstable();
    names.dedup();
    assert_eq!(names.len(), SUBSTANCES.len());
    for (name, _, light) in SUBSTANCES {
        assert!(0.0 <= light[0] && light[0] <= light[1] && light[1] <= EMISSION_MOST, "{name}");
    }
}

/// A mod of the earlier ray tracing keeps its rows: each reads in the new table's own reader, and each column is said.
#[test]
fn an_old_table_is_converted_and_each_column_said() {
    let text = "model\tmaterial\tclass\troughness\tmetal\tthickness\tkind\tdebake\tnote\nKuribo\tbody*\tmetal\t0.25\t1\t\tgold\t0.5\tshiny\nlamp\tglass\tglass\t1.5\t\t3\t\tauto\nleaf\tall\t\t0.4\n";
    let old = read(Kind::OldMaterials, text).unwrap();
    let said: Vec<(&str, Option<&str>)> = old.old.iter().map(|(_, name, now)| (*name, *now)).collect();
    assert_eq!(
        said,
        [
            ("model", Some("only")), ("material", Some("only")), ("class", Some("substance")), ("roughness", Some("set rough=")), ("metal", None),
            ("thickness", Some("set depth=")), ("kind", Some("substance")), ("debake", None), ("note", Some("reason")),
        ]
    );
    let rows: Vec<_> = old.rows.iter().filter_map(|r| converted(Kind::OldMaterials, r)).collect();
    assert_eq!(rows.len(), 2, "a row with no class keeps the game's");
    let new = read(Kind::Materials, &written(Kind::Materials, &rows)).unwrap();
    assert_eq!((new.rows[0].text("only"), new.rows[0].text("substance"), new.rows[0].text("set"), new.rows[0].text("reason")), ("Kuribo/body*", "gold", "rough=0.25", "shiny"));
    assert_eq!((new.rows[1].text("substance"), new.rows[1].text("set")), ("glass-pane", "rough=1 depth=3"));
    assert_eq!(key(Kind::OldMaterials, &old.rows[0]), key(Kind::Materials, &new.rows[0]), "it is the same row to another mod");

    let old = read(Kind::OldGlow, "# no header\nTorch\town\t120\t20 40\nclass:lamp\town\t-1\nsun/Body\t1 0.5 2\t9\n").unwrap();
    let rows: Vec<_> = old.rows.iter().filter_map(|r| converted(Kind::OldGlow, r)).collect();
    let new = read(Kind::Glow, &written(Kind::Glow, &rows)).unwrap();
    assert_eq!(new.rows.iter().map(|r| (r.text("only"), r.number("candela"))).collect::<Vec<_>>(), [("Torch", Some(120.0)), ("sun/Body", Some(9.0))]);
}

#[test]
fn a_tables_place_is_its_kind_in_any_case() {
    for (path, kind) in PATHS {
        assert_eq!((kind_of(&path.to_uppercase()), kind_of(&format!("/{path}")), kind.path()), (Some(kind), Some(kind), path));
    }
    for other in ["NebulaData/Materials.tsv.json", "Other/Materials.tsv", "NebulaData/RtOther.tsv", "Materials.tsv"] {
        assert_eq!(kind_of(other), None, "{other}");
    }
}

/// A table as it was read: the same rows at the same lines, whatever stood about them (a mark at the start, notes, spaces
/// round a cell, cells past an old table's header).
#[test]
fn a_table_read_gives_itself_again() {
    for (kind, text) in [
        (Kind::OldMaterials, "\u{feff}# a note\nmodel\tmaterial\tclass\tdebake\n\nkuribo\t body \tgloss\t0.5\r\n# more\nsea\tWater\t\t\tpast\n"),
        (Kind::OldGlow, "# lamps\nlamp\town\t40\n\nfire\t1 0.5 0.2\t9\t20 30\n"),
        (Kind::OldStages, "stage\twater_clear\nSurfingLv1Galaxy\t900\n"),
    ] {
        let first = read(kind, text).unwrap();
        let again = read(kind, &first.plain()).unwrap();
        let cells = |r: &Read| r.rows.iter().map(|row| (row.line, r.columns.iter().map(|c| row.text(c).to_string()).collect::<Vec<_>>())).collect::<Vec<_>>();
        assert_eq!(cells(&first), cells(&again), "{text:?}");
        assert!(!first.rows.is_empty() && first.columns == again.columns);
    }
}

/// What a table sets is said by the table its rows end in and what they are for, so an old table's row meets the new one's.
#[test]
fn rows_of_two_tables_meet_by_what_they_set() {
    let old = row_keys("nebuladata/RTGLOW.tsv", b"Lamp\town\t40\nfire\town\t9\n").unwrap();
    let new = row_keys("NebulaData/Glow.tsv", b"only\tcolour\tcandela\nlamp\town\t5\n").unwrap();
    assert_eq!(old.intersection(&new).cloned().collect::<Vec<_>>(), vec!["NebulaData/Glow.tsv\u{1f}lamp".to_string()]);
    assert_eq!(row_keys("NebulaData/Glow.tsv", b"only\tsparkle\nlamp\t5\n"), None, "a table with a fault sets nothing");
    assert_eq!(row_keys("ObjectData/Things.tsv", b"a\tb\n"), None);
}
