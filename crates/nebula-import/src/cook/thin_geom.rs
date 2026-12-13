//! Which double-sided materials are thin (audit 02 §4.3.5, §11.3; G-15). THIN is a cook output from geometry, never from
//! the pipeline's cull state: a cull-none draw of a closed solid (a character's body drawn double-sided) is a solid with a
//! two-sided raster, and only an open sheet or a twin sheet is a surface light passes through as a sheet.
//!
//! Measured on the model-wide edge graph, every triangle of every shape, positions welded by value in bind space
//! (pn_aen.rs weld, so a joint-local point is not mistaken for a bind-space one):
//!  - open sheet: more than 2 % of the material's triangle edges belong to only one triangle in the whole model;
//!  - twin sheet: at least half of the material's triangles have a reversed duplicate (the same three places, the other
//!    winding) somewhere in the model;
//!  - closed hull: the rest.
//! A material whose draws cull a side is not double-sided: it is never thin.

use std::collections::HashMap;

/// More than this share of a material's edges on the model's boundary makes it an open sheet.
pub const OPEN_EDGE_SHARE: f64 = 0.02;
/// At least this share of a material's triangles twinned (reversed) makes it a twin sheet.
pub const TWIN_SHARE: f64 = 0.5;

/// A material's geometric class (NebulaModelOpacity.thin in the OPAC section's sibling THIN).
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash, PartialOrd, Ord)]
#[repr(u8)]
pub enum ThinClass {
    /// Its draws cull a side (or it draws nothing).
    Culled = 0,
    OpenSheet = 1,
    TwinSheet = 2,
    ClosedHull = 3,
}

impl ThinClass {
    /// THIN: lit and traced as a sheet (both sides, transmission) only for open and twin sheets.
    pub fn thin(self) -> bool {
        matches!(self, ThinClass::OpenSheet | ThinClass::TwinSheet)
    }
    pub fn name(self) -> &'static str {
        match self {
            ThinClass::Culled => "-",
            ThinClass::OpenSheet => "open-sheet",
            ThinClass::TwinSheet => "twin-sheet",
            ThinClass::ClosedHull => "closed-hull",
        }
    }
}

/// What a material's class was measured from.
#[derive(Clone, Copy, PartialEq, Debug, Default)]
pub struct ThinMeasure {
    pub triangles: u64,
    pub edges: u64,
    pub boundary_edges: u64,
    pub twinned: u64,
}

impl ThinMeasure {
    pub fn boundary_share(&self) -> f64 {
        if self.edges == 0 { 0.0 } else { self.boundary_edges as f64 / self.edges as f64 }
    }
    pub fn twin_share(&self) -> f64 {
        if self.triangles == 0 { 0.0 } else { self.twinned as f64 / self.triangles as f64 }
    }
}

fn key2(p: u32, q: u32) -> u64 {
    (u64::from(p.min(q)) << 32) | u64::from(p.max(q))
}

/// Each material's class from the model's triangles (`(material, [place; 3])`, places welded model-wide) and each
/// material's cull state (`cull[m]`: 0 none, as nebula_game_api.h NEBULA_CULL_NONE). Materials no triangle draws are
/// Culled.
pub fn classify(materials: usize, cull: &[u8], triangles: &[(u32, [u32; 3])]) -> Vec<(ThinClass, ThinMeasure)> {
    // Model-wide: how many triangles hold each edge, and each place triple's two windings.
    let mut edge_count: HashMap<u64, u32> = HashMap::with_capacity(triangles.len() * 2);
    let mut windings: HashMap<[u32; 3], (u32, u32)> = HashMap::with_capacity(triangles.len());
    for (_, p) in triangles {
        if p[0] == p[1] || p[1] == p[2] || p[2] == p[0] {
            continue;
        }
        for k in 0..3 {
            *edge_count.entry(key2(p[k], p[(k + 1) % 3])).or_insert(0) += 1;
        }
        let (sorted, even) = canonical(*p);
        let e = windings.entry(sorted).or_insert((0, 0));
        if even {
            e.0 += 1;
        } else {
            e.1 += 1;
        }
    }
    let mut measures = vec![ThinMeasure::default(); materials];
    for (m, p) in triangles {
        let Some(measure) = measures.get_mut(*m as usize) else { continue };
        if p[0] == p[1] || p[1] == p[2] || p[2] == p[0] {
            continue;
        }
        measure.triangles += 1;
        for k in 0..3 {
            measure.edges += 1;
            if edge_count.get(&key2(p[k], p[(k + 1) % 3])) == Some(&1) {
                measure.boundary_edges += 1;
            }
        }
        let (sorted, _) = canonical(*p);
        if let Some(&(even, odd)) = windings.get(&sorted) {
            if even > 0 && odd > 0 {
                measure.twinned += 1;
            }
        }
    }
    measures
        .into_iter()
        .enumerate()
        .map(|(m, measure)| {
            let class = if cull.get(m).copied().unwrap_or(1) != 0 || measure.triangles == 0 {
                ThinClass::Culled
            } else if measure.twin_share() >= TWIN_SHARE {
                ThinClass::TwinSheet
            } else if measure.boundary_share() > OPEN_EDGE_SHARE {
                ThinClass::OpenSheet
            } else {
                ThinClass::ClosedHull
            };
            (class, measure)
        })
        .collect()
}

/// A triangle's places sorted, and whether its winding is an even permutation of that order.
fn canonical(p: [u32; 3]) -> ([u32; 3], bool) {
    let mut s = p;
    s.sort_unstable();
    let first = p.iter().position(|&x| x == s[0]).unwrap();
    (s, p[(first + 1) % 3] == s[1])
}

/// THIN, for the tracer and optional: a byte a material, its ThinClass (bit 7 set when thin).
pub fn thin_section(classes: &[(ThinClass, ThinMeasure)]) -> Vec<u8> {
    classes.iter().map(|(c, _)| *c as u8 | if c.thin() { 0x80 } else { 0 }).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A closed tetrahedron (4 places, 4 triangles, every edge held twice).
    fn tetra(m: u32, base: u32) -> Vec<(u32, [u32; 3])> {
        let (a, b, c, d) = (base, base + 1, base + 2, base + 3);
        vec![(m, [a, b, c]), (m, [a, d, b]), (m, [b, d, c]), (m, [c, d, a])]
    }

    #[test]
    fn a_closed_hull_drawn_double_sided_is_not_thin() {
        let classes = classify(1, &[0], &tetra(0, 0));
        assert_eq!(classes[0].0, ThinClass::ClosedHull);
        assert!(!classes[0].0.thin());
        assert_eq!(classes[0].1.boundary_edges, 0);
    }

    #[test]
    fn an_open_card_is_an_open_sheet_and_a_reversed_pair_is_a_twin_sheet() {
        let card = vec![(0, [0, 1, 2]), (0, [0, 2, 3])];
        let classes = classify(1, &[0], &card);
        assert_eq!(classes[0].0, ThinClass::OpenSheet);
        assert!(classes[0].0.thin());
        // The same card with its back drawn as its own reversed triangles: a twin sheet (every edge held twice).
        let twin = vec![(0, [0, 1, 2]), (0, [0, 2, 3]), (0, [2, 1, 0]), (0, [3, 2, 0])];
        let classes = classify(1, &[0], &twin);
        assert_eq!(classes[0].1.boundary_edges, 0);
        assert_eq!(classes[0].0, ThinClass::TwinSheet);
    }

    #[test]
    fn culling_draws_are_never_thin_whatever_their_shape() {
        let card = vec![(0, [0, 1, 2])];
        assert_eq!(classify(1, &[1], &card)[0].0, ThinClass::Culled);
        assert_eq!(classify(1, &[2], &card)[0].0, ThinClass::Culled);
    }

    #[test]
    fn edges_are_counted_over_the_whole_model_not_the_material() {
        // Material 0 is half a hull and material 1 the other half: together closed, so material 0 is a closed hull
        // although its own triangles alone would be an open sheet.
        let mut t = tetra(0, 0);
        t[2].0 = 1;
        t[3].0 = 1;
        let classes = classify(2, &[0, 0], &t);
        assert_eq!(classes[0].0, ThinClass::ClosedHull);
        assert_eq!(classes[1].0, ThinClass::ClosedHull);
    }

    #[test]
    fn the_section_marks_thin_classes() {
        let classes = classify(2, &[0, 0], &[(0, [0, 1, 2])]);
        assert_eq!(thin_section(&classes), vec![ThinClass::OpenSheet as u8 | 0x80, ThinClass::Culled as u8]);
    }
}
