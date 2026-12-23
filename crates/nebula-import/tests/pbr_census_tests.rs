//! The surface census over the game's disc, and the pictures its rows are reviewed by.

use nebula_import::cook::census_invariants::each_model;
use nebula_import::cook::debake_map::{clean_model, Art, At, Laid};
use nebula_import::cook::art_split::{self, Split};
use std::io::Write;

const SIDE: usize = 80;

/// One picture of a model from the front, a little above and to the right: which shape each pixel shows and where on it.
fn look(laid: &Laid, shapes: &[usize], frame: &[usize]) -> Vec<Option<(usize, At, f64)>> {
    let (right, up, toward) = ([0.866, 0.0, -0.5], [-0.171, 0.94, -0.296], [0.47, 0.342, 0.814]);
    let dot = |a: [f64; 3], b: [f64; 3]| a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    let (mut low, mut high) = ([f64::MAX; 2], [f64::MIN; 2]);
    for &s in frame {
        for &v in &laid.posed[s].indices {
            let p = laid.posed[s].positions[v as usize];
            for (k, x) in [dot(p, right), dot(p, up)].into_iter().enumerate() {
                (low[k], high[k]) = (low[k].min(x), high[k].max(x));
            }
        }
    }
    let size = (high[0] - low[0]).max(high[1] - low[1]).max(1e-3) * 1.04;
    let middle = [(low[0] + high[0]) / 2.0, (low[1] + high[1]) / 2.0];
    let mut out: Vec<Option<(usize, At, f64)>> = vec![None; SIDE * SIDE];
    let mut depth = vec![f64::MIN; SIDE * SIDE];
    for &s in shapes {
        let posed = &laid.posed[s];
        let cull = laid.ir.materials.get(laid.ir.shapes[s].material as usize).map_or(0, |m| m.cull);
        for t in posed.indices.chunks_exact(3) {
            let v = [0, 1, 2].map(|k: usize| t[k] as usize);
            let q = v.map(|v| {
                let p = posed.positions[v];
                [((dot(p, right) - middle[0]) / size + 0.5) * SIDE as f64, (0.5 - (dot(p, up) - middle[1]) / size) * SIDE as f64, dot(p, toward)]
            });
            let whole = (q[1][0] - q[0][0]) * (q[2][1] - q[0][1]) - (q[2][0] - q[0][0]) * (q[1][1] - q[0][1]);
            if whole.abs() < 1e-12 || !whole.is_finite() || (cull == 2 && whole < 0.0) || (cull == 1 && whole > 0.0) {
                continue;
            }
            let span = |k: usize| {
                let (a, b) = q.iter().fold((f64::MAX, f64::MIN), |(l, h), q| (l.min(q[k]), h.max(q[k])));
                (a.floor().max(0.0) as usize, (b.ceil().max(0.0) as usize).min(SIDE))
            };
            let ((x0, x1), (y0, y1)) = (span(0), span(1));
            for y in y0..y1 {
                for x in x0..x1 {
                    let p = [x as f64 + 0.5, y as f64 + 0.5];
                    let edge = |a: [f64; 3], b: [f64; 3]| ((a[0] - p[0]) * (b[1] - p[1]) - (b[0] - p[0]) * (a[1] - p[1])) / whole;
                    let share = [edge(q[1], q[2]), edge(q[2], q[0]), edge(q[0], q[1])];
                    if share.iter().any(|&b| b < -1e-9) {
                        continue;
                    }
                    let z = share[0] * q[0][2] + share[1] * q[1][2] + share[2] * q[2][2];
                    if z > depth[y * SIDE + x] {
                        depth[y * SIDE + x] = z;
                        let n = [0, 1, 2].map(|k: usize| (0..3).map(|c| share[c] * posed.normals[v[c]][k]).sum::<f64>());
                        out[y * SIDE + x] = Some((s, At { corner: v, share }, 0.6 + 0.4 * dot(n, [0.3, 0.8, 0.52]).abs().min(1.0)));
                    }
                }
            }
        }
    }
    out
}

/// What the split says the surface is at a point, as a picture.
fn colour(art: &Art, shape: usize, at: &At) -> [f64; 3] {
    let [r, g, b, _] = art.show(shape, at, false);
    [r, g, b]
}

/// PBR_DISC, PBR_OUT (a folder): one line a material in facts.tsv and its three pictures in cells.bin (it on its model,
/// it alone, its first map), for the contact sheets materials.tsv was reviewed by.
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn write_the_review_cells() {
    let disc = std::env::var("PBR_DISC").unwrap();
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap());
    std::fs::create_dir_all(&out).unwrap();
    let made = each_model(disc.as_ref(), &|file, hash, ir| {
        let laid = Laid::new(ir).unwrap();
        let splits: Vec<Option<Split>> = ir.materials.iter().map(|m| art_split::split(m).ok()).collect();
        let clean = clean_model(&laid, &splits, &|_| Some([0.02, 0.9]));
        let drawn: Vec<usize> = (0..ir.shapes.len()).filter(|&s| !laid.posed[s].indices.is_empty() && splits.get(ir.shapes[s].material as usize).is_some()).collect();
        let whole = look(&laid, &drawn, &drawn);
        let stem = file.rsplit('/').next().unwrap().rsplit_once('.').map_or("", |s| s.0).to_lowercase();
        let mut rows = Vec::new();
        for (i, m) in ir.materials.iter().enumerate() {
            let Some(split) = &splits[i] else {
                rows.push((format!("{file}\t{stem}\t{}\tUNSPLIT", m.name), Vec::new()));
                continue;
            };
            let art = Art { laid: &laid, m, split };
            let (signature, program) = laid.signature(m, split);
            let mut cells = vec![40u8; SIDE * SIDE * 9];
            let mut put = |cell: usize, n: usize, c: [f64; 3]| {
                for k in 0..3 {
                    cells[(cell * SIDE * SIDE + n) * 3 + k] = (c[k] * 255.0) as u8;
                }
            };
            for (n, hit) in whole.iter().enumerate() {
                if let Some((s, at, light)) = hit {
                    let own = ir.shapes[*s].material as usize;
                    let o = Art { laid: &laid, m: &ir.materials[own], split: splits[own].as_ref().unwrap_or(split) };
                    let c = colour(&o, *s, at).map(|v| v * light);
                    put(0, n, if own == i { c } else { [0.25 * (c[0] + c[1] + c[2]) / 3.0 + 0.08; 3] });
                }
            }
            let mine: Vec<usize> = laid.shapes_of(i).filter(|s| drawn.contains(s)).collect();
            for (n, hit) in look(&laid, &mine, &mine).iter().enumerate() {
                if let Some((s, at, light)) = hit {
                    put(1, n, colour(&art, *s, at).map(|v| v * light));
                }
            }
            if let Some((p, _)) = split.maps_in_order().first().and_then(|&n| laid.picture(m, n)) {
                for n in 0..SIDE * SIDE {
                    let t = p.at([(n % SIDE) as f64 / SIDE as f64, (n / SIDE) as f64 / SIDE as f64], [1, 1]);
                    put(2, n, [t[0], t[1], t[2]]);
                }
            }
            let c = &clean[i];
            let (points, area) = art.points(i, 256);
            let mut mean = [0.0; 4];
            for (shape, at) in &points {
                let v = art.show(*shape, at, false);
                (0..4).for_each(|k| mean[k] += v[k] / points.len() as f64);
            }
            let names = |maps: Vec<u8>| maps.iter().map(|&n| m.textures.get(n as usize).and_then(|&t| ir.textures.get(t as usize)).map_or("?".into(), |t| t.name.clone())).collect::<Vec<_>>().join(",");
            let rows_of = split.rows_in_order().iter().map(|(r, tint)| format!("{}{:.0}", if *tint { "t" } else { "" }, art_split::row_value(m, *r) * 255.0)).collect::<Vec<_>>().join(" ");
            rows.push((
                format!(
                    "{file}\t{stem}\t{}\t{signature:016x}\t{program:016x}\t{}\t{}\t{}\t{:?}\t{:?}\t{:.3}\t{:.3}\t{:.3}\t{:.2}\t{}\t{}\t{:.0}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{hash:016x}\t{i}",
                    m.name,
                    split.cover.name(),
                    if split.lit { "lit" } else { "unlit" },
                    if split.mirror.is_some() { "mirror" } else { "-" },
                    split.review,
                    c.how,
                    c.before,
                    c.after,
                    c.within,
                    c.over,
                    c.painted.map(|v| format!("{v:.4}")).join(" "),
                    c.albedo.map(|v| format!("{v:.4}")).join(" "),
                    area,
                    mean.map(|v| format!("{v:.3}")).join(" "),
                    art_split::check_art(m, split, 64, 7).map_or("-".to_string(), |w| format!("{w:.4}")),
                    names(split.maps_in_order()),
                    names(split.view_maps.iter().copied().collect()),
                    c.varies,
                    rows_of,
                    m.cull,
                ),
                cells,
            ));
        }
        rows
    })
    .unwrap();
    let mut facts = std::io::BufWriter::new(std::fs::File::create(out.join("facts.tsv")).unwrap());
    let mut cells = std::io::BufWriter::new(std::fs::File::create(out.join("cells.bin")).unwrap());
    let mut at = 0;
    for (line, picture) in made.into_iter().flatten() {
        writeln!(facts, "{}\t{line}", if picture.is_empty() { "-".to_string() } else { at.to_string() }).unwrap();
        at += usize::from(!picture.is_empty());
        cells.write_all(&picture).unwrap();
    }
}

/// PBR_DISC, PBR_OUT: every emitter of the game (particles.jsonl) and what the game's own table starts on which model
/// (effects.tsv), which particles_substances.tsv was written from.
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn write_the_emitters() {
    use nebula_import::cook::effects;
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap());
    let game = nebula_import::cook::census_invariants::emitters(std::env::var("PBR_DISC").unwrap().as_ref()).unwrap();
    let all = effects::extract(&game.particles, &game.names, &|_| true);
    let mut text = String::new();
    for (name, particle) in all["replace"].as_object().unwrap() {
        text.push_str(&serde_json::json!({ "name": name, "particle": particle }).to_string());
        text.push('\n');
    }
    std::fs::write(out.join("particles.jsonl"), text).unwrap();
    let lines: String = game.started.iter().map(|s| format!("{}\t{}\t{}\n", s.group, s.unique, s.particles.join(" "))).collect();
    std::fs::write(out.join("effects.tsv"), lines).unwrap();
}

/// PBR_DISC, PBR_OUT: every sky and sun the stages place, with its turn (skies.tsv), which celestial.tsv was written from.
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn write_the_placed_skies() {
    use nebula_import::cook::table::{column_hash, Cell, TableIr};
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap());
    let mut text = String::new();
    nebula_import::cook::census_invariants::each_table(std::env::var("PBR_DISC").unwrap().as_ref(), &mut |file, t: &TableIr| {
        let at = |name: &str| t.columns.iter().position(|c| c.hash == column_hash(name));
        let (Some(name), Some(x), Some(y), Some(z)) = (at("name"), at("dir_x"), at("dir_y"), at("dir_z")) else { return };
        for row in &t.rows {
            let Cell::Text(n) = &row[name] else { continue };
            let n = String::from_utf8_lossy(n);
            let f = |k: usize| if let Cell::Bits(b) = row[k] { f32::from_bits(b) } else { 0.0 };
            if file.contains("StageObjInfo") || n.ends_with("Sky") || n.ends_with("SkyA") || n.ends_with("Air") || n.starts_with("VR") || n.starts_with("Vr") || n.contains("Sun") {
                text.push_str(&format!("{file}\t{n}\t{} {} {}\n", f(x), f(y), f(z)));
            }
        }
    })
    .unwrap();
    std::fs::write(out.join("skies.tsv"), text).unwrap();
}

/// PBR_DISC, PBR_OUT: where every material of every sky model stands, seen from its middle (bodies.tsv).
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn write_the_sky_bodies() {
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap());
    let made = each_model(std::env::var("PBR_DISC").unwrap().as_ref(), &|file, _, ir| {
        let stem = file.rsplit('/').next().unwrap().to_lowercase();
        if !(stem.contains("sky") || stem.starts_with("vr") || stem.contains("air")) {
            return String::new();
        }
        let laid = Laid::new(ir).unwrap();
        (0..ir.materials.len())
            .filter_map(|i| nebula_import::cook::celestial::seen(&laid, i).map(|s| (i, s)))
            .map(|(i, s)| format!("{stem}\t{}\t{:.4} {:.4} {:.4}\t{:.2}\t{:.4} {:.4} {:.4}\n", ir.materials[i].name, s.toward[0], s.toward[1], s.toward[2], s.radius, s.mean[0], s.mean[1], s.mean[2]))
            .collect()
    })
    .unwrap();
    std::fs::write(out.join("bodies.tsv"), made.concat()).unwrap();
}

/// PBR_DISC, PBR_OUT: the sky cubes as pictures (a cross of linear light, encoded), with their stars' count, their
/// brightest spot and the windows of the room skies.
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn write_the_sky_cubes() {
    use nebula_import::cook::{celestial, sky_hdr};
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap()).join("skies");
    std::fs::create_dir_all(&out).unwrap();
    let stages = celestial::shipped().unwrap();
    let side = 256;
    let made = each_model(std::env::var("PBR_DISC").unwrap().as_ref(), &|file, _, ir| {
        let stem = file.rsplit('/').next().unwrap().rsplit_once('.').unwrap().0.to_lowercase();
        let stage = stages.iter().find(|s| s.sky.contains(&stem))?;
        let laid = Laid::new(ir).unwrap();
        let mut sky = sky_hdr::Drawn::new(&[(&stem, &laid)]).draw(stage, side);
        let before = sky.whole();
        sky.take_stars();
        let after = sky.whole();
        let mut picture = vec![0u8; 4 * side * 3 * side * 3];
        for face in 0..6 {
            let (cx, cy) = [(2, 1), (0, 1), (1, 0), (1, 2), (1, 1), (3, 1)][face];
            for n in 0..side * side {
                let c = sky.light[face * side * side + n];
                let at = ((cy * side + n / side) * 4 * side + cx * side + n % side) * 3;
                (0..3).for_each(|k| picture[at + k] = (c[k].powf(1.0 / 2.2) * 255.0) as u8);
            }
        }
        let mut png = png::Encoder::new(std::fs::File::create(out.join(format!("{stem}.png"))).unwrap(), 4 * side as u32, 3 * side as u32);
        png.set_color(png::ColorType::Rgb);
        png.write_header().unwrap().write_image_data(&picture).unwrap();
        let (d, times) = sky.brightest();
        Some(format!("{stem}: {} stars, whole {before:.3?} then {after:.3?}, brightest {d:.3?} at {times:.1} times the mean", sky.stars.len()))
    })
    .unwrap();
    made.into_iter().flatten().for_each(|l| println!("{l}"));
}

/// PBR_DISC, PBR_OUT: the whole section of the game (pbr.npbr) and its skies' texels, cooked twice to the same bytes and
/// read back; prints what is in it and how near its records stand to the game's art. PBR_SIDE: the largest side a sky's
/// face is cooked at (4096, the game's, where it is not given).
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn the_discs_section_is_one_form() {
    use nebula_import::cook::pbr_pack::{cook, sum, Pack};
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap()).join("npbr");
    std::fs::create_dir_all(&out).unwrap();
    let side = std::env::var("PBR_SIDE").map_or(nebula_import::cook::sky_hdr::SIDE_MOST, |s| s.parse().unwrap());
    let tables = nebula_import::cook::census_invariants::shipped().unwrap();
    let disc = std::env::var("PBR_DISC").unwrap();
    let mut sums = Vec::new();
    let began = std::time::Instant::now();
    let (pack, report) = cook(disc.as_ref(), &tables, side, &mut |s| {
        assert_eq!(sum(&s.bytes), s.sum);
        std::fs::write(out.join(format!("{}.sky", s.name)), &s.bytes)?;
        sums.push((s.name, s.bytes.len() as u64, s.sum));
        Ok(())
    })
    .unwrap();
    println!("cooked in {:.0} s", began.elapsed().as_secs_f64());
    let bytes = pack.to_bytes();
    assert_eq!(Pack::read(&bytes).unwrap(), pack);
    println!(
        "{} bytes: {} signatures, {} records, {} uses, {} maps, {} stages, {} skies, {} stars",
        bytes.len(),
        pack.keys.len(),
        pack.records.len(),
        pack.uses.len(),
        pack.maps.len(),
        pack.stages.len(),
        pack.skies.len(),
        pack.stars.len()
    );
    for (name, wanted, own, faint) in &report.skies {
        let s = pack.skies.iter().find(|s| s.name == *name).unwrap();
        println!("{name}: {} a side (its art asks for {wanted}), {} bytes, {own} stars and {faint} faint ones, fill {:.4?}", s.side, s.bytes, s.fill);
    }
    let mut off: Vec<f64> = report.fits.iter().map(|f| f.2.off).collect();
    off.sort_by(f64::total_cmp);
    let at = |q: f64| off[((off.len() - 1) as f64 * q) as usize];
    println!("{} surfaces; a record's colour is off its art by {:.4} (half), {:.4} (nine tenths), {:.4} (99 in 100), {:.4} at most", off.len(), at(0.5), at(0.9), at(0.99), at(1.0));
    assert!(at(0.5) < 0.001 && at(0.9) < 0.12, "the records hold the art's colours");
    println!("with a map {}, with the vertex colour {}", report.fits.iter().filter(|f| f.2.map).count(), report.fits.iter().filter(|f| f.2.vertex).count());
    let mut lines: Vec<String> = report.fits.iter().map(|(model, material, f)| format!("{:.4}\t{model}\t{material}\t{}\t{}\n", f.off, f.map, f.vertex)).collect();
    lines.sort_by(|a, b| b.cmp(a));
    std::fs::write(out.join("fits.tsv"), lines.concat()).unwrap();
    for s in &pack.stages {
        println!("{}: {:.3?}", s.name, s.sky);
    }
    std::fs::write(out.join("pbr.npbr"), &bytes).unwrap();
    assert_eq!(sums, pack.skies.iter().map(|r| (r.name.clone(), r.bytes, r.sum)).collect::<Vec<_>>());
    // The skies' sums are in the section: one form of it is one form of them.
    let (again, _) = cook(disc.as_ref(), &tables, side, &mut |_| Ok(())).unwrap();
    assert!(again.to_bytes() == bytes, "cooked twice, one form");
}

/// Every split surface's colour as the disc has it at full light and as the cook keeps it, with its row (albedo.tsv).
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn write_the_albedos() {
    use nebula_import::cook::census_invariants::{corpus, shipped};
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap());
    let tables = shipped().unwrap();
    let disc = corpus(std::env::var("PBR_DISC").unwrap().as_ref(), &tables).unwrap();
    let mut text = String::from("model\tmaterial\tsignature\tsubstance\tpainted r\tg\tb\talbedo r\tg\tb\tlive\tvaries\tset albedo\treason\n");
    for f in &disc.surfaces {
        let Some((row, _)) = tables.of(f) else { continue };
        let v = |c: [f64; 3]| format!("{:.4}\t{:.4}\t{:.4}", c[0], c[1], c[2]);
        let set = row.set.albedo.map_or(String::new(), |a| format!("{:.3},{:.3},{:.3}", a[0], a[1], a[2]));
        text += &format!("{}\t{}\t{:016x}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\n", f.model, f.material, f.signature, row.substance,
                         v(f.painted), v(f.albedo), u8::from(f.live), u8::from(f.varies), set, row.reason);
    }
    std::fs::write(out.join("albedo.tsv"), text).unwrap();
}

/// PBR_DISC, PBR_OUT: the fifteen rules over the whole disc. Prints each rule's counts and writes what it lists
/// (census.txt); fails as the cook does.
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn the_disc_passes_the_fifteen_rules() {
    use nebula_import::cook::census_invariants::{corpus, gate, judge, name_rules, old_sources, shipped, sources};
    use nebula_import::cook::debake::Cleaned;
    use nebula_import::cook::debake_map::How;
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap());
    let tables = shipped().unwrap();
    let disc = corpus(std::env::var("PBR_DISC").unwrap().as_ref(), &tables).unwrap();
    let verdicts = judge(&disc, &tables, &sources());
    let signatures: std::collections::BTreeSet<u64> = disc.surfaces.iter().filter(|f| f.unsplit.is_none()).map(|f| f.signature).collect();
    let count = |test: &dyn Fn(&nebula_import::cook::census_invariants::Fact) -> bool| disc.surfaces.iter().filter(|f| test(f)).count();
    let painted = |how: How| matches!(how, How::Vertex(_));
    let mut text = format!(
        "{} models, {} materials, {} signatures, {} not split, {} looks by the view left\n",
        disc.surfaces.iter().map(|f| f.model.as_str()).collect::<std::collections::BTreeSet<_>>().len(),
        disc.surfaces.len(),
        signatures.len(),
        count(&|f| f.unsplit.is_some()),
        disc.surfaces.iter().map(|f| f.view).sum::<usize>(),
    );
    text += &format!(
        "painted by vertex {}: follow the normal before {}, after {} in all, {} within their own tints; not cleaned {}\n",
        count(&|f| painted(f.how)),
        count(&|f| painted(f.how) && f.before >= 0.1),
        count(&|f| painted(f.how) && f.after >= 0.1),
        count(&|f| painted(f.how) && f.after >= 0.1 && f.within >= 0.1),
        count(&|f| f.how == How::Vertex(Cleaned::Left)),
    );
    text += &format!("{} surfaces read a colour a clip moves\n", count(&|f| f.pulse));
    text += &format!("{} stages, {} emitters\n", disc.stages.len(), disc.emitters.len());
    for v in &verdicts {
        text += &format!("{} {:<50} checked {:>6}  passed {:>6}  failed {:>4}  listed {:>4}\n", v.id, v.what, v.checked, v.passed(), v.failures.len(), v.review.len());
    }
    for (file, old) in old_sources() {
        text += &format!("the first tracer's {file}: {} lines that read a name\n", name_rules(old).1.len());
    }
    print!("{text}");
    for v in &verdicts {
        v.failures.iter().for_each(|f| text += &format!("{} FAILS {f}\n", v.id));
        v.review.iter().for_each(|f| text += &format!("{} listed {f}\n", v.id));
    }
    std::fs::write(out.join("census.txt"), text).unwrap();
    gate(&verdicts).unwrap();

    // What the audit found wrong (section 3.7), by the substance each must be now. A model or a material that ends in
    // `*` stands for every one that begins so; a list of substances: one of them.
    let is = |pattern: &str, name: &str| pattern.strip_suffix('*').map_or(pattern == name, |p| name.starts_with(p));
    for (model, material, want) in KNOWN {
        let mut seen = 0;
        for f in disc.surfaces.iter().filter(|f| is(model, &f.model) && is(material, &f.material)) {
            let (row, _) = tables.of(f).unwrap();
            assert!(want.split(' ').any(|w| w == row.substance), "{}/{} is {}, not {want}", f.model, f.material, row.substance);
            seen += 1;
        }
        assert!(seen > 0, "the disc has no {model}/{material}");
        println!("{model}/{material}: {seen} surfaces, {want}");
    }
    let set = |model: &str, material: &str| {
        let f = disc.surfaces.iter().find(|f| f.model == model && f.material == material).unwrap();
        tables.of(f).unwrap().0.set.clone()
    };
    assert!(set("peanutmudplanet", "MudMat_v").wet, "dry earth, wet where its painted glint lay");
    assert_eq!(set("electricrail", "SparkMat").proxy, Some(nebula_import::cook::materials_table::Proxy::Tube));
}

const KNOWN: &[(&str, &str, &str)] = &[
    ("beemariowing", "*", "membrane"),
    ("honeyqueenwing", "*", "membrane"),
    ("bossstinkbugwing", "*", "membrane"),
    ("starpiece", "*", "gem"),
    ("starpiecedummy", "*", "gem"),
    ("starpiecemother", "*", "gem"),
    ("starpiececluster", "*", "gem not-drawn"),
    ("shootingstar", "*", "gem"),
    ("kinopiogoodsstarpiece", "*", "gem"),
    ("peanutmudplanet", "MudMat_v", "mud-wet"),
    ("coconuttreeleaf", "*", "leaf"),
    ("flower", "*", "petal"),
    ("flowerblue", "*", "petal"),
    ("springflower", "Hana*", "petal"),
    ("springflower", "Leaf_v", "leaf"),
    ("ufobluestarcupsule", "BlueStarMat*", "star"),
    ("icemountainplanet", "AIceBack01_v", "ice"),
    ("icemountainplanet", "Ice01_v", "ice"),
    ("icemountainplanet", "marb0*", "ice-frosted"),
    ("icemountainseesaw*", "Amarb01L_v", "ice-frosted"),
    ("icemountainseesaw*", "BIceBack01_v", "ice"),
    ("iceringfireplanet", "Ice_01_v", "ice"),
    ("iceringfireplanet", "Ice_02_v", "ice"),
    ("fruitpeelplanet", "aoringo_v", "fruit-skin"),
    ("fruitpeelplanet", "kaditu_v", "fruit-flesh"),
    ("watermelon", "*", "fruit-skin"),
    ("astrodomebedroom", "Bed*", "cotton felt"),
    ("astrodomebedroom", "bedcloth00_v", "cotton"),
    ("rosetta*", "RosettaHairMat_v", "hair"),
    ("birthdaycakeplanet*", "cream*", "cream"),
    ("birthdaycakeplanet*", "sponge*", "cake"),
    ("*", "HiLightMat*", "not-drawn"),
    ("*", "CrystalFaceMat*", "not-drawn"),
    ("lavabegoman*", "MetalMat", "steel steel-brushed"),
    ("ufo*", "MetalMat*", "steel steel-brushed"),
    ("biribiribegomanspike*", "MetalMat_v", "steel"),
    ("vsbegomanspikeplanet", "MetalMat_v", "steel"),
    ("electricrail*", "*", "energy"),
    ("neckdragon", "Renga_v", "brick"),
    ("driftwood", "*", "wood"),
    ("submarinevolcanoplanet", "SandA_v", "sand"),
    ("miniaturegalaxyunknown", "RockMat_v", "rock"),
];
