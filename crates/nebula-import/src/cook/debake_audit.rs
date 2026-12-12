//! A dev report of what de-baking does to a game's models (`nebula-import debake-audit`): for each material that
//! de-bakes, in each file the cook meets it in, how many vertices it holds, how strongly they are lifted, how many sit
//! at the cap or would clip, and whether the directional fit held. It reads what the cook computes anyway and
//! changes nothing: while no audit runs, `note` is never called and the cook is what it was.
//!
//! One row a (file, model stem, material) in a tab separated table, sorted by those three:
//!
//! - `source`: `vertex` (the vertex colour's light) or `map` (the first map's, debake_map.rs);
//! - `strength`: `auto` or the `debake` the table gave the material;
//! - `vertices`: how many it holds in the meshes taken; `lifted`: the share with a gain over 1.01;
//! - `median_gain`, `p95_gain`: of the light's gain (luminance after over luminance before; 1 where the colour stays);
//! - `at_cap`: the share with a channel's gain within 1.5 % of GAIN_CAP; `clip`: the share whose gain before the clip
//!   guard times its brightest channel is over 1 (the guard then holds it back);
//! - `r2`, `fit`: the directional fit's R2 over the material's lit points (empty: not fitted) and whether it held
//!   (R2 at least 0.30: the directional part is taken out), `median_l`: the median luminance of the painted colour
//!   (linear), `edge_hue` and `edge_lum`: the mean change of hue (the sum of the three channels' share of the luminance)
//!   and of luminance (against the pair's mean) between the two ends of an edge, in meshes' own triangles: a smooth
//!   bake is under 0.1, a painted pattern over 0.3.

use super::debake::{luma, Diagnostics, Mesh, Reference, Strength, GAIN_CAP};
use super::model_ir::ModelIr;
use std::collections::HashMap;
use std::sync::Mutex;

static ROWS: Mutex<Option<Vec<Row>>> = Mutex::new(None);

/// A light's colour under this (8 / 255 in sRGB, linear) is black paint and is not counted in an edge's change.
const BLACK: f64 = 8.0 / 255.0 / 12.92;

#[derive(Clone, Debug, PartialEq)]
pub struct Row {
    pub file: String,
    pub stem: String,
    pub material: String,
    pub source: &'static str,
    pub strength: String,
    pub vertices: usize,
    pub lifted: f64,
    pub median_gain: f64,
    pub p95_gain: f64,
    pub at_cap: f64,
    pub clip: f64,
    pub r2: Option<f64>,
    pub fit_held: bool,
    pub median_l: f64,
    pub edge_hue: f64,
    pub edge_lum: f64,
}

/// Starts collecting; `take` ends it.
pub fn start() {
    *ROWS.lock().unwrap_or_else(|e| e.into_inner()) = Some(Vec::new());
}

pub fn active() -> bool {
    ROWS.lock().unwrap_or_else(|e| e.into_inner()).is_some()
}

/// The rows collected, sorted, and stops collecting.
pub fn take() -> Vec<Row> {
    let mut rows = ROWS.lock().unwrap_or_else(|e| e.into_inner()).take().unwrap_or_default();
    rows.sort_by(|a, b| (&a.file, &a.stem, &a.material).cmp(&(&b.file, &b.stem, &b.material)));
    rows
}

fn quantile(values: &mut [f64], q: f64) -> f64 {
    if values.is_empty() {
        return 1.0;
    }
    values.sort_by(f64::total_cmp);
    values[((values.len() - 1) as f64 * q).round() as usize]
}

/// A model's rows, from what the cook gave de-baking (`inputs`, one for each mesh of the model's shapes) and what it
/// got back; added to the collection when it runs. A mesh that took nothing (no positions given) adds no vertices.
pub(super) fn note(
    ir: &ModelIr,
    stem: &str,
    inputs: &[Mesh],
    gains: &[Vec<[f64; 3]>],
    diagnostics: &Diagnostics,
    used: &HashMap<u32, Reference>,
    strength: &dyn Fn(u32) -> Strength,
) {
    let rows = rows_of(ir, stem, &super::texture::naming_file(), inputs, gains, diagnostics, used, strength);
    if let Some(all) = ROWS.lock().unwrap_or_else(|e| e.into_inner()).as_mut() {
        all.extend(rows);
    }
}

#[allow(clippy::too_many_arguments)]
fn rows_of(
    ir: &ModelIr,
    stem: &str,
    file: &str,
    inputs: &[Mesh],
    gains: &[Vec<[f64; 3]>],
    diagnostics: &Diagnostics,
    used: &HashMap<u32, Reference>,
    strength: &dyn Fn(u32) -> Strength,
) -> Vec<Row> {
    let mut materials: Vec<u32> = inputs.iter().filter(|m| !m.positions.is_empty()).map(|m| m.material).collect();
    materials.sort_unstable();
    materials.dedup();
    let mut out = Vec::new();
    for material in materials {
        let (mut gain, mut level, mut capped, mut clipped, mut lifted, mut count) = (Vec::new(), Vec::new(), 0usize, 0usize, 0usize, 0usize);
        let (mut hue_sum, mut lum_sum, mut edges) = (0.0, 0.0, 0usize);
        let mut by_map = false;
        for (k, mesh) in inputs.iter().enumerate().filter(|(_, m)| m.material == material && !m.positions.is_empty()) {
            by_map |= !mesh.map.is_empty();
            let empty = Vec::new();
            let mesh_gain = gains.get(k).unwrap_or(&empty);
            for v in 0..mesh.positions.len() {
                let colour = mesh.painted(v);
                let g = mesh_gain.get(v).copied().unwrap_or([1.0; 3]);
                let l = luma(colour);
                let light = if l > 1e-9 { luma([colour[0] * g[0], colour[1] * g[1], colour[2] * g[2]]) / l } else { 1.0 };
                gain.push(light);
                level.push(l);
                lifted += usize::from(light > 1.01);
                capped += usize::from(g.iter().any(|&x| x >= GAIN_CAP * 0.985));
                let asked = diagnostics.unguarded.get(k).and_then(|u| u.get(v)).copied().unwrap_or(1.0);
                clipped += usize::from(asked * colour.iter().copied().fold(0.0f64, f64::max) > 1.0 + 1e-9);
                count += 1;
            }
            for t in mesh.indices.chunks_exact(3) {
                for (a, b) in [(t[0], t[1]), (t[1], t[2]), (t[2], t[0])] {
                    let (pa, pb) = (a as usize, b as usize);
                    if pa >= mesh.positions.len() || pb >= mesh.positions.len() {
                        continue;
                    }
                    let (ca, cb) = (mesh.painted(pa), mesh.painted(pb));
                    let (la, lb) = (luma(ca), luma(cb));
                    if la < BLACK || lb < BLACK {
                        continue;
                    }
                    hue_sum += (0..3).map(|c| (ca[c] / la - cb[c] / lb).abs()).sum::<f64>();
                    lum_sum += (la - lb).abs() / (0.5 * (la + lb));
                    edges += 1;
                }
            }
        }
        if count == 0 {
            continue;
        }
        let Some(m) = ir.materials.get(material as usize) else { continue };
        let r2 = diagnostics.fit_r2.get(&material).copied();
        let mean = |sum: f64| if edges > 0 { sum / edges as f64 } else { 0.0 };
        let share = |n: usize| n as f64 / count as f64;
        out.push(Row {
            file: file.to_string(),
            stem: stem.to_string(),
            material: m.name.clone(),
            source: if by_map { "map" } else { "vertex" },
            strength: match strength(material) {
                Strength::Auto => "auto".to_string(),
                Strength::Fixed(s) => format!("{s}"),
            },
            vertices: count,
            lifted: share(lifted),
            median_gain: quantile(&mut gain, 0.5),
            p95_gain: quantile(&mut gain, 0.95),
            at_cap: share(capped),
            clip: share(clipped),
            r2,
            fit_held: used.get(&material).is_some_and(|r| r.fit.is_some()),
            median_l: quantile(&mut level, 0.5),
            edge_hue: mean(hue_sum),
            edge_lum: mean(lum_sum),
        });
    }
    out
}

/// The rows as the report's table.
pub fn table(rows: &[Row]) -> String {
    let mut text = String::from("file\tstem\tmaterial\tsource\tstrength\tvertices\tlifted\tmedian_gain\tp95_gain\tat_cap\tclip\tr2\tfit\tmedian_l\tedge_hue\tedge_lum\n");
    for r in rows {
        let r2 = r.r2.map_or(String::new(), |v| format!("{v:.3}"));
        text.push_str(&format!(
            "{}\t{}\t{}\t{}\t{}\t{}\t{:.4}\t{:.3}\t{:.3}\t{:.4}\t{:.4}\t{}\t{}\t{:.4}\t{:.4}\t{:.4}\n",
            r.file, r.stem, r.material, r.source, r.strength, r.vertices, r.lifted, r.median_gain, r.p95_gain, r.at_cap, r.clip, r2,
            if r.fit_held { "held" } else { "no" }, r.median_l, r.edge_hue, r.edge_lum
        ));
    }
    text
}

/// Runs `cook` (an import of a disc, which cooks every model) while collecting, and writes the report to `report`: the
/// number of rows. The game cooked is the default cook's, byte for byte.
pub fn run(report: &std::path::Path, cook: impl FnOnce() -> anyhow::Result<()>) -> anyhow::Result<usize> {
    struct Collecting;
    impl Drop for Collecting {
        fn drop(&mut self) {
            take();
        }
    }
    start();
    let _collecting = Collecting;
    cook()?;
    let rows = take();
    std::fs::write(report, table(&rows))?;
    Ok(rows.len())
}

#[cfg(test)]
mod tests {
    use super::super::debake;
    use super::super::model_ir::{MaterialIr, ModelIr};
    use super::*;

    /// A flat grid of 5 x 5 points, spacing 20, facing up, one material.
    fn grid(paint: &dyn Fn(usize, usize) -> [f64; 3]) -> (Vec<[f32; 3]>, Vec<[f32; 3]>, Vec<[f64; 3]>, Vec<u32>) {
        let (mut positions, mut colours) = (Vec::new(), Vec::new());
        for y in 0..5 {
            for x in 0..5 {
                positions.push([20.0 * x as f32, 0.0, 20.0 * y as f32]);
                colours.push(paint(x, y));
            }
        }
        let mut indices = Vec::new();
        for y in 0..4u32 {
            for x in 0..4u32 {
                let a = y * 5 + x;
                indices.extend_from_slice(&[a, a + 5, a + 1, a + 1, a + 5, a + 6]);
            }
        }
        let normals = vec![[0.0, 1.0, 0.0]; 25];
        (positions, normals, colours, indices)
    }

    #[test]
    fn a_row_counts_what_the_cook_did() {
        // Two lit planes (0.6) and a plane in shade (0.1), one material: the shade is lifted (a third of the
        // vertices), the lit ones are not, so the median is the lit planes' and the 95th percentile the shade's.
        let mut ir = ModelIr::default();
        ir.materials.push(MaterialIr { name: "Wall_v".into(), ..Default::default() });
        let lit = grid(&|_, _| [0.6, 0.6, 0.6]);
        let shade = grid(&|_, _| [0.1, 0.1, 0.1]);
        let far: Vec<[f32; 3]> = shade.0.iter().map(|p| [p[0] + 1000.0, p[1], p[2]]).collect();
        let far2: Vec<[f32; 3]> = lit.0.iter().map(|p| [p[0] + 2000.0, p[1], p[2]]).collect();
        let meshes = [
            Mesh { positions: &lit.0, normals: &lit.1, colors: &[], indices: &lit.3, material: 0, map: &lit.2 },
            Mesh { positions: &far, normals: &shade.1, colors: &[], indices: &shade.3, material: 0, map: &shade.2 },
            Mesh { positions: &far2, normals: &lit.1, colors: &[], indices: &lit.3, material: 0, map: &lit.2 },
        ];
        let (gains, used, diagnostics) = debake::gains_inner(&meshes, &|_| Strength::Auto, &HashMap::new(), true);
        let rows = rows_of(&ir, "wall", "StageData/Test.arc/wall.bdl", &meshes, &gains, &diagnostics, &used, &|_| Strength::Auto);
        assert_eq!(rows.len(), 1);
        let r = &rows[0];
        assert_eq!((r.file.as_str(), r.stem.as_str(), r.material.as_str(), r.source, r.strength.as_str()), ("StageData/Test.arc/wall.bdl", "wall", "Wall_v", "map", "auto"));
        assert_eq!(r.vertices, 75);
        assert!((r.lifted - 1.0 / 3.0).abs() < 1e-9, "the shaded third is lifted: {}", r.lifted);
        assert!((r.median_gain - 1.0).abs() < 1e-6 && r.p95_gain > 2.0, "{} {}", r.median_gain, r.p95_gain);
        assert!((r.median_l - 0.6).abs() < 1e-6, "{}", r.median_l);
        assert_eq!((r.at_cap, r.clip), (0.0, 0.0));
        assert!(r.r2.map_or(true, |v| v < 0.01), "a flat plane has no facing to fit: {:?}", r.r2);
        assert!(!r.fit_held);
        assert_eq!((r.edge_hue, r.edge_lum), (0.0, 0.0), "even paint");
        assert!(table(&rows).lines().nth(1).unwrap().starts_with("StageData/Test.arc/wall.bdl\twall\tWall_v\tmap\tauto\t75\t"));
    }

    /// The rows of a tab separated table (the first line that is no comment is its header), by column name.
    fn named_rows(text: &str) -> Vec<HashMap<String, String>> {
        let mut lines = text.lines().map(|l| l.trim_end_matches('\r')).filter(|l| !l.is_empty() && !l.starts_with('#'));
        let head: Vec<String> = lines.next().expect("a header").split('\t').map(str::to_string).collect();
        lines.map(|l| head.iter().cloned().zip(l.split('\t').map(str::to_string).chain(std::iter::repeat(String::new()))).collect()).collect()
    }

    fn number(row: &HashMap<String, String>, column: &str) -> f64 {
        row[column].parse().unwrap_or_else(|_| panic!("{column} of {:?} is not a number", row["material"]))
    }

    /// Every `debake` of data/rt_materials.tsv is a row the audit measured (data/debake_measured.tsv), with the
    /// number the audit's rule for its group gives, and the table gives that number to that material: a
    /// row nobody measured, a measurement no row uses, a number the numbers do not support or one the cook does not
    /// read as written is refused. The totals stay what the audit supports: some rows, a small share of the 6221
    /// materials that de-bake on the disc.
    #[test]
    fn the_shipped_overrides_are_the_measured_ones() {
        let table = named_rows(include_str!("../../data/rt_materials.tsv"));
        let owner = |stem: &str, material: &str| OWNER_DEBAKE.iter().any(|(s, m, _, _)| *s == stem && *m == material);
        let reader = debake::Overrides::shipped();
        for (stem, material, value, why) in OWNER_DEBAKE {
            let rows: Vec<f64> = table.iter().filter(|r| r["model"].eq_ignore_ascii_case(stem) && r["material"] == material && !r["debake"].trim().is_empty()).map(|r| number(r, "debake")).collect();
            assert_eq!(rows, [value], "{stem} {material}: the owner's debake {value} ({why}), one row");
            assert_eq!(reader.strength(stem, material), Strength::Fixed(value), "{stem} {material} is read as written");
        }
        let shipped: Vec<(String, String, f64)> = table
            .iter()
            .filter(|r| !r["debake"].trim().is_empty() && !owner(&r["model"].to_ascii_lowercase(), &r["material"]))
            .map(|r| (r["model"].to_ascii_lowercase(), r["material"].clone(), number(r, "debake")))
            .collect();
        let measured: Vec<_> = named_rows(include_str!("../../data/debake_measured.tsv")).into_iter().filter(|r| !owner(&r["stem"], &r["material"])).collect();
        let mut keys: Vec<(String, String)> = shipped.iter().map(|(s, m, _)| (s.clone(), m.clone())).collect();
        keys.sort();
        keys.dedup();
        assert_eq!(keys.len(), shipped.len(), "no material has two debake rows");
        assert_eq!(measured.len(), shipped.len(), "a measurement for every override and an override for every measurement");
        assert!((100..=400).contains(&shipped.len()) && shipped.len() * 20 <= DISC_MATERIALS, "{} overrides", shipped.len());
        let table = debake::Overrides::shipped();
        let mut groups: HashMap<String, usize> = HashMap::new();
        for row in &measured {
            let (stem, material) = (row["stem"].as_str(), row["material"].as_str());
            let value = number(row, "debake");
            assert!(
                shipped.iter().any(|(s, m, v)| s == stem && m == material && *v == value),
                "{stem} {material}: the table has no debake {value}"
            );
            assert_eq!(table.strength(stem, material), Strength::Fixed(value), "{stem} {material} is read as written");
            let (lifted, hue, level, held) = (number(row, "lifted"), number(row, "edge_hue"), number(row, "median_l"), row["fit"] == "held");
            let cap = number(row, "at_cap");
            assert!(number(row, "vertices") >= 1.0);
            match row["group"].as_str() {
                "A1" => {
                    assert_eq!(value, 0.0);
                    assert!(has_one_of(material, &["decal", "shadow", "line", "grad"]) || stem.ends_with("shadow"), "{stem} {material}: named for no decal");
                    assert!(lifted >= 0.10, "{stem} {material}: auto lifted {lifted}");
                }
                "A2" => {
                    assert_eq!(value, 0.0);
                    assert!(!held && level >= 0.03 && hue >= 1.0 && lifted >= 0.10, "{stem} {material}: {held} {level} {hue} {lifted}");
                }
                "C" => {
                    assert!([0.3, 0.5, 0.8].contains(&value), "{stem} {material}: {value}");
                    assert!(!held && level >= 0.20 && cap > 0.05, "{stem} {material}: {held} {level} {cap}");
                    assert!(number(row, "at_cap_after") <= 0.05, "{stem} {material}: still {} at the cap", number(row, "at_cap_after"));
                    assert!(number(row, "median_gain_after") >= 1.0 && number(row, "median_gain_after") <= number(row, "median_gain") + 1e-9);
                }
                "D" => {
                    // Dark art the game shows dark, by its picture: dark paint auto lifts to the cap.
                    assert_eq!(value, 0.0);
                    assert!(level < 0.16 && cap >= 0.39 && lifted >= 0.50, "{stem} {material}: {level} {cap} {lifted}");
                }
                other => panic!("{stem} {material}: group {other}"),
            }
            *groups.entry(row["group"].clone()).or_default() += 1;
        }
        assert_eq!(groups.len(), 4, "every group has rows: {groups:?}");
    }

    /// The debake shares the owner set over the audit's measure (12-09, rt_census.rs TIER_A and SOFT_BEINGS): the
    /// test above checks each is the table's one row for its material, read as written, and leaves it out of the
    /// measured rows' match.
    const OWNER_DEBAKE: [(&str, &str, f64, &str); 8] = [
        ("dossun", "Body_v(3)", 0.3, "a Thwomp's stone: at the measured 0.5 it traced pale"),
        ("honeyqueenmiddle", "FurHoneyQueenBody_v", 0.3, "the Honey Queen's fur: at the measured 0.5 it traced pale"),
        ("kuribo", "KuriboAll_v", 0.3, "the Goombas' brown: at the measured 0.5 they traced pale"),
        ("penguingoodshat", "mat_penguin_v", 0.3, "a penguin's colours: at the measured 0.5 they traced pale"),
        ("starduststartplanet", "MetalC_v", 1.0, "Space Junk's start platform: bare metal, its baked light taken out"),
        ("starduststartplanet", "MetalE_v", 1.0, "Space Junk's start platform: bare metal, its baked light taken out"),
        ("assemblyblockplanet", "MetalC_v", 1.0, "Space Junk's assembly planet: bare metal as the start platform's"),
        ("assemblyblockplanet", "MetalE_v", 1.0, "Space Junk's assembly planet: bare metal as the start platform's"),
    ];

    /// The materials of the US disc that de-bake, as the audit counted them (6221 rows, one a material of a model).
    const DISC_MATERIALS: usize = 6221;

    /// Whether `material` has one of `words` in it, in any case.
    fn has_one_of(material: &str, words: &[&str]) -> bool {
        let lower = material.to_ascii_lowercase();
        words.iter().any(|w| lower.contains(w))
    }

    #[test]
    fn a_pattern_has_edges_and_a_deep_shade_reaches_the_cap_and_a_bright_colour_clips() {
        let mut ir = ModelIr::default();
        ir.materials.push(MaterialIr { name: "Pattern_v".into(), ..Default::default() });
        let lit = grid(&|_, _| [0.8, 0.8, 0.8]);
        // Deep shade, a red check on a green one (hue changes at every edge), and one bright orange it cannot lift.
        let deep = grid(&|x, y| match (x + y) % 2 {
            _ if (x, y) == (0, 0) => [0.0; 3], // black paint: no hue to compare
            0 => [0.02, 0.003, 0.003],
            _ => [0.003, 0.02, 0.003],
        });
        let far: Vec<[f32; 3]> = deep.0.iter().map(|p| [p[0] + 1000.0, p[1], p[2]]).collect();
        let bright = grid(&|_, _| [0.95, 0.5, 0.1]);
        let far2: Vec<[f32; 3]> = bright.0.iter().map(|p| [p[0] + 2000.0, p[1], p[2]]).collect();
        let meshes = [
            Mesh { positions: &lit.0, normals: &lit.1, colors: &[], indices: &lit.3, material: 0, map: &lit.2 },
            Mesh { positions: &far, normals: &deep.1, colors: &[], indices: &deep.3, material: 0, map: &deep.2 },
            Mesh { positions: &far2, normals: &bright.1, colors: &[], indices: &bright.3, material: 0, map: &bright.2 },
        ];
        let (gains, used, diagnostics) = debake::gains_inner(&meshes, &|_| Strength::Fixed(1.0), &HashMap::new(), true);
        let rows = rows_of(&ir, "wall", "f", &meshes, &gains, &diagnostics, &used, &|_| Strength::Fixed(1.0));
        let r = &rows[0];
        assert_eq!(r.strength, "1");
        assert!(r.at_cap > 0.2, "the deep shade takes the cap: {}", r.at_cap);
        assert!(r.clip > 0.0 && r.clip < 0.5, "only the bright one would clip: {}", r.clip);
        assert!(r.edge_hue > 0.05 && r.edge_hue.is_finite() && r.edge_lum.is_finite(), "the check's hue changes at its edges: {} {}", r.edge_hue, r.edge_lum);
    }
}
