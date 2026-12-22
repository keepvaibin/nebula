//! The one reader of a mod's tables (luma_validate::tables, which the cook's one_reader calls) against the meaning the cook
//! gives their rows, which reads the shipped tables too: what one refuses the other does, at the same line, so no table
//! passes the check and fails in the cook (M-5), and what both read is the same rows.

use crate::cook::pack_tables::{kind_of, one_reader, Kind, PackTables};
use luma_validate::tables;

const PATHS: [(&str, Kind); 5] = [
    ("NebulaData/RtMaterials.tsv", Kind::Materials),
    ("NebulaData/RtGlow.tsv", Kind::Glow),
    ("NebulaData/RtWater.tsv", Kind::Water),
    ("NebulaData/RtStages.tsv", Kind::Stages),
    ("NebulaData/RtEffects.tsv", Kind::Effects),
];

/// The line each reader refuses `text` at; None: it reads.
fn lines(path: &str, text: &str) -> (Option<u32>, Option<u32>) {
    let cook = PackTables::default().take(kind_of(path).unwrap(), "T", text).err().map(|error| {
        let said = format!("{error:#}");
        // `T line 3 ...`; a table with no header is refused with no line.
        said.strip_prefix("T line ").map_or(1, |rest| rest.chars().take_while(char::is_ascii_digit).collect::<String>().parse().unwrap())
    });
    let check = tables::read(tables::kind_of(path).unwrap(), text).err().map(|faults| faults[0].line);
    (check, cook)
}

/// The cook's 21 faults (pack_tables.rs), and every cell of every column given what it cannot hold.
#[test]
fn the_check_refuses_what_the_cook_refuses_at_the_same_line() {
    let head = "# a note\nmodel\tmaterial\tclass\temission\ttraced\tkind\tdebake\n";
    let of = |body: &str| format!("{head}{body}\n");
    let cases: [(usize, String); 21] = [
        (0, "model\tmaterial\tsparkle\nkuribo\tbody\t1\n".into()),
        (0, "model\tclass\nkuribo\tmetal\n".into()),
        (0, "model\tmodel\tmaterial\n".into()),
        (0, of("kuribo\tbody\tshiny")),
        (0, of("\tbody")),
        (0, of("kuribo\tbody\t\t1 2")),
        (0, of("kuribo\tbody\t\t\tshown")),
        (0, of("kuribo\tbody\t\t\t\tbronze")),
        (0, of("kuribo\tbody\t\t\t\t\t1.5")),
        (0, of("ok\tbody\t\t\t\t\t0.5\nkuribo\tbody\t\t\t\t\tmuch")),
        (0, "# only a note\n".into()),
        (2, "model\tmaterial\tdepth\nsea\tWater\n".into()),
        (2, "model\tmaterial\twave_scale\nsea\tWater\t2\n".into()),
        (2, "model\tmaterial\ttwin_backface\nsea\tWater\t2\n".into()),
        (1, "# lamps\nlamp\town\n".into()),
        (1, "lamp\t1 2\t40\n".into()),
        (1, "lamp\town\tmuch\n".into()),
        (3, "stage\tair\nEggStarGalaxy\t0.5\n".into()),
        (3, "stage\tsun\nA\tnone\nA\tkey\n".into()),
        (4, "effect\tluminance\tbehaviour\nSpark\t5\tfast\n".into()),
        (4, "effect\tclass\nSpark\tsparkle\n".into()),
    ];
    for (which, text) in cases {
        let (check, cook) = lines(PATHS[which].0, &text);
        assert!(check.is_some() && check == cook, "{text:?}: the check {check:?}, the cook {cook:?}");
    }
    // Each column by itself, with cells good for some column and bad for others: both readers say the same of each.
    let columns: [(usize, &str, &[&str]); 4] = [
        (0, "model\tmaterial", &["class", "roughness", "metal", "ior", "thickness", "tint keep", "body", "shine", "emission", "note", "traced", "kind", "through", "debake", "colour"]),
        (2, "model\tmaterial", &["twin_backface", "wave_scale"]),
        (3, "stage", &["sun", "sun gain", "sun_size", "ambient gain", "sky gain", "exposure low", "exposure high", "air", "air colour", "water clear", "wave scale", "shadow sets", "note", "water hue", "sky hue", "water"]),
        (4, "effect", &["class", "luminance", "behaviour", "shape", "owner"]),
    ];
    let cells = [
        "", "0", "1", "-1", "0.005", "0.5", "1e9", "nan", "inf", "x", "0.2 0.4 0.6", "0.2  0.4 0.6", "0 0 0", "1 2", "1 2 3 4", "2 2 2", "-1 0 0", "auto", "AUTO", "key",
        "none", "object", "keep", "hidden", "Lens", "hot", "art", "gold", "Platinum", "program", "metal", "Glass", "water_foam", "fire or lava", "Flicker", "bubble", "0.5,0.5,0.5", "\u{66}",
    ];
    let mut read = 0;
    for (which, key, names) in columns {
        for name in names {
            for cell in cells {
                let row = key.split('\t').map(|_| "A").collect::<Vec<_>>().join("\t");
                let text = format!("{key}\t{name}\n{row}\t{cell}\n");
                let (check, cook) = lines(PATHS[which].0, &text);
                assert_eq!(check, cook, "{name} {cell:?} of {}", PATHS[which].0);
                read += u32::from(check.is_none());
            }
        }
    }
    assert!(read > 200, "{read} of these read");
    for (colour, candela, spot) in [("own", "40", ""), ("own", "-1", "20 30"), ("OWN", "1", ""), ("1 1 1", "1", "30 20"), ("1 1 -1", "1", ""), ("own", "1", "0 20"), ("own", "1", "20 91"), ("own", "", "")] {
        let (check, cook) = lines(PATHS[1].0, &format!("lamp\t{colour}\t{candela}\t{spot}\n"));
        assert_eq!(check, cook, "{colour:?} {candela:?} {spot:?}");
    }
}

/// The game's own five tables read in the validator's reader as in the cook's, row for row of those that name one.
#[test]
fn the_games_tables_read_in_both() {
    for (path, text) in [
        (PATHS[0].0, include_str!("../data/rt_materials.tsv")),
        (PATHS[1].0, include_str!("../data/rt_glow.tsv")),
        (PATHS[2].0, include_str!("../data/rt_water.tsv")),
        (PATHS[3].0, include_str!("../data/rt_stages.tsv")),
        (PATHS[4].0, include_str!("../data/rt_effects.tsv")),
    ] {
        assert_eq!(lines(path, text), (None, None), "{path}");
        let kind = tables::kind_of(path).unwrap();
        let table = tables::read(kind, text).unwrap();
        // Each row it is converted to reads in the new table's reader.
        let rows: Vec<_> = table.rows.iter().filter_map(|row| tables::converted(kind, row)).collect();
        if !rows.is_empty() {
            let mut faults = tables::read(tables::becomes_kind(kind), &tables::written(tables::becomes_kind(kind), &rows)).err().unwrap_or_default();
            faults.retain(|f| f.why != "Rt.Again"); // the earlier tables may give one surface two rows
            assert!(faults.is_empty(), "{path}: {:?}", &faults[..faults.len().min(5)]);
        }
    }
}

/// What the cook keeps of a table read by the one reader is what its meaning alone keeps of the file.
#[test]
fn the_cook_keeps_the_same_rows_through_the_one_reader() {
    for (path, text) in [
        (PATHS[0].0, include_str!("../data/rt_materials.tsv")),
        (PATHS[1].0, include_str!("../data/rt_glow.tsv")),
        (PATHS[2].0, include_str!("../data/rt_water.tsv")),
        (PATHS[3].0, include_str!("../data/rt_stages.tsv")),
        (PATHS[4].0, include_str!("../data/rt_effects.tsv")),
        (PATHS[0].0, "\u{feff}# a note\r\nmodel\tmaterial\tclass\tdebake\r\n\r\nkuribo\tbody\tgloss\t0.5\r\n"),
    ] {
        let kind = kind_of(path).unwrap();
        let (mut through, mut alone) = (PackTables::default(), PackTables::default());
        through.add(kind, "T", text).unwrap();
        alone.take(kind, "T", text.trim_start_matches('\u{feff}')).unwrap();
        assert_eq!(through.materials, alone.materials, "{path}");
        assert_eq!(through.debake, alone.debake, "{path}");
        assert_eq!(through.water, alone.water, "{path}");
        assert_eq!(through.stages, alone.stages, "{path}");
        assert_eq!(through.effects, alone.effects, "{path}");
        let rows = |tables: &PackTables| -> Vec<Vec<String>> {
            let lines = tables.glow.iter().flat_map(|t| t.lines()).filter(|l| !l.trim().is_empty() && !l.starts_with('#'));
            lines.map(|l| l.trim_end().split('\t').map(|c| c.trim().to_string()).collect()).collect()
        };
        assert_eq!(rows(&through), rows(&alone), "{path}");
    }
    // A table the one reader refuses is refused, in the meaning's words where it has some.
    let said = format!("{:#}", one_reader(Kind::Water, "NebulaData/RtWater.tsv", "model\tmaterial\twave_scale\nsea\tWater\t2\n").unwrap_err());
    assert!(said.starts_with("NebulaData/RtWater.tsv line 2 (sea Water): wave_scale"), "{said}");
}
