//! How the pictures of every material's art lie on its mesh, over the game's disc: what a finished colour picture can be
//! made of (cook/finished.rs) and what cannot.

use nebula_import::cook::art_split::{self, Node, Split};
use nebula_import::cook::census_invariants::{each_model, shipped};
use nebula_import::cook::debake::debakes;
use nebula_import::cook::debake_map::Laid;
use nebula_import::cook::pbr_pack::{self, Gathered};
use nebula_import::cook::programs::Written;
use std::collections::BTreeSet;

/// PBR_DISC, PBR_OUT (a folder): layers.tsv, one line a material whose art reads a picture of the mesh: its coordinates.
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn write_the_layers() {
    let disc = std::env::var("PBR_DISC").unwrap();
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap());
    std::fs::create_dir_all(&out).unwrap();
    let made = each_model(disc.as_ref(), &|file, _, ir| {
        let laid = Laid::new(ir).unwrap();
        let mut rows = Vec::new();
        for (i, m) in ir.materials.iter().enumerate() {
            let Ok(split): Result<Split, _> = art_split::split(m) else { continue };
            let mut fetches = BTreeSet::new();
            let mut vertex = BTreeSet::new();
            for &id in &split.art {
                split.full.maps(id, &mut fetches);
                split.full.walk(id, &mut |n| {
                    if let Node::Vertex(a, c) = n {
                        vertex.insert((*a, *c));
                    }
                });
            }
            let layers: Vec<String> = fetches
                .iter()
                .map(|f| (f.map, f.coord, f.warped))
                .collect::<BTreeSet<_>>()
                .into_iter()
                .map(|(map, coord, warped)| {
                    let c = m.coords.get(usize::from(coord));
                    let x = c.and_then(|c| m.matrices.iter().find(|x| u32::from(x.slot) == c.matrix));
                    let p = laid.picture(m, map);
                    format!(
                        "{map}:{}:{}:{}{}:{}x{}:w{}{}:{}",
                        c.map_or(99, |c| c.source),
                        c.map_or(99, |c| c.kind),
                        x.map_or("-".into(), |x| format!("m{}[{:.3},{:.3},{:.3},{:.3},{:.3}]", x.info & 0x3F, x.scale[0], x.scale[1], x.rotation, x.translation[0], x.translation[1])),
                        if warped { "~" } else { "" },
                        p.map_or(0, |p| p.0.width),
                        p.map_or(0, |p| p.0.height),
                        p.map_or(9, |p| p.1[0]),
                        p.map_or(9, |p| p.1[1]),
                        if p.is_some_and(|p| p.0.varies()) { "p" } else { "flat" },
                    )
                })
                .collect();
            if layers.is_empty() {
                continue;
            }
            // The mesh's range of each coordinate source a layer reads.
            let mut ranges = Vec::new();
            for source in fetches.iter().filter_map(|f| m.coords.get(usize::from(f.coord))).map(|c| c.source).filter(|s| (4..=11).contains(s)).collect::<BTreeSet<_>>() {
                let k = usize::from(source - 4);
                let (mut low, mut high) = ([f32::MAX; 2], [f32::MIN; 2]);
                for s in laid.shapes_of(i) {
                    let mesh = &laid.meshes[s];
                    if !mesh.has_coord(k) {
                        continue;
                    }
                    for v in 0..laid.posed[s].positions.len() {
                        let uv = mesh.coord(v, k);
                        for a in 0..2 {
                            (low[a], high[a]) = (low[a].min(uv[a]), high[a].max(uv[a]));
                        }
                    }
                }
                ranges.push(format!("{source}:{:.3}..{:.3},{:.3}..{:.3}", low[0], high[0], low[1], high[1]));
            }
            let stem = file.rsplit('/').next().unwrap().rsplit_once('.').map_or("", |s| s.0).to_lowercase();
            rows.push(format!(
                "{stem}\t{i}\t{}\t{file}\t{}\t{}\t{}\t{}\n",
                m.name,
                split.cover.name(),
                vertex.iter().map(|(a, c)| format!("{a}{c}")).collect::<Vec<_>>().join(","),
                layers.join(" "),
                ranges.join(" "),
            ));
        }
        rows
    })
    .unwrap();
    let mut rows: Vec<String> = made.into_iter().flatten().collect();
    rows.sort();
    std::fs::write(out.join("layers.tsv"), rows.concat()).unwrap();
    println!("{} materials whose art reads a map", rows.len());
}

/// PBR_DISC, PBR_OUT (a folder): gains.tsv, one line a material whose corners have a gain that takes painted light out:
/// whether the shader applies it (the game file's gains are applied where they stand), how it was found and how much.
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn write_the_corner_gains() {
    let disc = std::env::var("PBR_DISC").unwrap();
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap());
    std::fs::create_dir_all(&out).unwrap();
    let tables = shipped().unwrap();
    let made = each_model(disc.as_ref(), &|file, hash, ir| {
        let mut gathered = Gathered::default();
        let Some((stops, _)) = gathered.model(file, hash, ir, &tables, &Written::unknown()) else { return Vec::new() };
        let records: std::collections::BTreeMap<u32, _> = gathered.materials().map(|(_, m, r)| (m, r.clone())).collect();
        let stem = file.rsplit('/').next().unwrap().rsplit_once('.').map_or("", |s| s.0).to_lowercase();
        let mut rows = Vec::new();
        for (i, m) in ir.materials.iter().enumerate() {
            let mine = || (0..ir.shapes.len()).filter(|&s| ir.shapes[s].material as usize == i).flat_map(|s| stops[s].iter());
            let most = mine().fold(0.0f64, |a, &v| a.max(v));
            let least = mine().fold(0.0f64, |a, &v| a.min(v));
            if most <= 1.0 / 128.0 && least >= -1.0 / 128.0 {
                continue;
            }
            let Some(record) = records.get(&(i as u32)) else { continue };
            let vertex = record.art.vertex_on_map || record.art.vertex_on_base;
            rows.push(format!(
                "{stem}\t{i}\t{}\t{}\t{}\t{}\t{most:.3}\t{least:.3}\n",
                m.name,
                if vertex { "record-uses-vertex" } else { "no-vertex" },
                if debakes(m) { "corner-paint" } else { "map-paint" },
                if record.texture[0] & 0xFFFFF == 0xFFFFF { "flat" } else { "map" },
            ));
        }
        rows
    })
    .unwrap();
    let mut rows: Vec<String> = made.into_iter().flatten().collect();
    rows.sort();
    let count = |f: &dyn Fn(&[&str]) -> bool| rows.iter().filter(|r| f(&r.trim_end().split('\t').collect::<Vec<_>>())).count();
    println!(
        "{} materials with corner gains; {} of them in records that use no vertex colour: {} map paint ({} at twice as bright or more), {} corner paint ({} at the format's limit)",
        rows.len(),
        count(&|r| r[3] == "no-vertex"),
        count(&|r| r[3] == "no-vertex" && r[4] == "map-paint"),
        count(&|r| r[3] == "no-vertex" && r[4] == "map-paint" && r[6].parse::<f64>().unwrap() >= 1.0),
        count(&|r| r[3] == "no-vertex" && r[4] == "corner-paint"),
        count(&|r| r[3] == "no-vertex" && r[4] == "corner-paint" && r[6].parse::<f64>().unwrap() >= 3.99),
    );
    std::fs::write(out.join("gains.tsv"), rows.concat()).unwrap();
}

/// PBR_DISC, PBR_OUT (a folder): the whole section cooked with its finished pictures. finished.tsv: a line a material
/// with its record's distance from its art (fits), unfinished.tsv: a line a material that needed a picture and has
/// none, pictures/: each picture's record by its hash.
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn write_the_finished_pictures() {
    let disc = std::env::var("PBR_DISC").unwrap();
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap());
    std::fs::create_dir_all(out.join("pictures")).unwrap();
    let tables = shipped().unwrap();
    let mut gathered = pbr_pack::gather(disc.as_ref(), &tables).unwrap();
    let pictures = gathered.take_pictures();
    let mut unfinished: Vec<String> = gathered
        .unfinished()
        .iter()
        .map(|(model, material, off, apart, why)| format!("{model}\t{material}\t{off:.4}\t{apart:.4}\t{}\n", why.map_or("no-gain".into(), |w| format!("{w:?}"))))
        .collect();
    unfinished.sort();
    let mut read: Vec<String> = gathered
        .pictured()
        .iter()
        .map(|(model, material, hash, before, after, apart)| format!("{model}\t{material}\t{hash:016x}\t{before:.4}\t{after:.4}\t{apart:.4}\n"))
        .collect();
    read.sort();
    std::fs::write(out.join("pictured.tsv"), read.concat()).unwrap();
    println!("{} materials read one", read.len());
    let mut tinted: Vec<String> = gathered
        .tinted()
        .iter()
        .map(|(model, material, before, after, map)| format!("{model}\t{material}\t{before:.4}\t{after:.4}\t{}\n", if *map { "map" } else { "none" }))
        .collect();
    tinted.sort();
    std::fs::write(out.join("tinted.tsv"), tinted.concat()).unwrap();
    println!("{} materials given corner tints", tinted.len());
    let (pack, report) = gathered.cook(&tables, 16, &mut |_| Ok(())).unwrap();
    let made: std::collections::BTreeSet<u64> = pack.maps.iter().filter(|m| m[1] & !0xFF == pbr_pack::finished::MADE_MARK).map(|m| m[0]).collect();
    assert!(made.iter().all(|h| pictures.contains_key(h)), "a picture the records name is not among those written");
    assert_eq!(made.len(), pictures.len(), "a picture written that no record names");
    let bytes: usize = pictures.values().map(Vec::len).sum();
    let mut fits: Vec<String> = report.fits.iter().map(|(model, material, fit)| format!("{model}\t{material}\t{:.4}\t{}\n", fit.off, fit.map)).collect();
    fits.sort();
    for (hash, record) in &pictures {
        std::fs::write(out.join("pictures").join(format!("{hash:016x}.ntex")), record).unwrap();
    }
    let off = |limit: f64| report.fits.iter().filter(|(_, _, f)| f.off > limit).count();
    let mut why = std::collections::BTreeMap::new();
    for line in &unfinished {
        *why.entry(line.trim_end().rsplit('\t').next().unwrap().to_string()).or_insert(0usize) += 1;
    }
    println!("{} surfaces; off their art by more than 0.10: {}, by more than 0.02: {}", report.fits.len(), off(0.10), off(0.02));
    println!("{} finished pictures, {:.1} MB", pictures.len(), bytes as f64 / 1e6);
    println!("needed one and have none: {} {why:?}", unfinished.len());
    let now: std::collections::BTreeMap<String, f64> = report.fits.iter().map(|(model, material, fit)| (format!("{model}\t{material}"), fit.off)).collect();
    let mut still = std::collections::BTreeMap::new();
    for line in &unfinished {
        let part: Vec<&str> = line.trim_end().split('\t').collect();
        if now.get(&format!("{}\t{}", part[0], part[1])).is_some_and(|&off| off > 0.10) {
            *still.entry(part[4].to_string()).or_insert(0usize) += 1;
        }
    }
    println!("of those, still off by more than 0.10: {still:?}");
    std::fs::write(out.join("unfinished.tsv"), unfinished.concat()).unwrap();
    std::fs::write(out.join("finished-fits.tsv"), fits.concat()).unwrap();
}
