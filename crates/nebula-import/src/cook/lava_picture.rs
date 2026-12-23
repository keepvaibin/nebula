// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! Lava's own picture, for the tracer (rt_thick.hlsli, rt_thick_lava.hlsli): how much light each place of a lava gives, and
//! how high its crust stands there, both read from the game's own picture.
//!
//! The game draws lava as a bright red picture with yellow lines, all of it within one screen's brightness, and its smaller
//! levels are painted flat orange (LavaSun: means 207 26 4 at the first, 255 137 0 at the last), so a pool a little way
//! off was a flat yellow plate. Real lava is dark where it has a skin and gives nearly all its light from the cracks between
//! (glow goes with a high power of the temperature). So the picture's brightness is taken for the temperature: a place's
//! light is its colour times a power of its brightness, the power chosen so that the lines give VEINS times the light of the
//! middle of the picture. The smaller levels are the true means of that light (texture.rs glow_record), so a pool gives the
//! same light near and far, and the light it casts is the light it shows.
//!
//! rgb: the light over the light its row sets, in LIGHT_MOST-ths. Alpha: the height, 255 the plates, low the melt in the cracks.

use super::art_split::Split;
use super::debake_map::{Art, Laid, Picture};

/// How many times the light of the picture's middle its lines give. A choice for the eye: between a skin at 900 C and
/// melt at 1150 C the visible light differs by far more, and a skin with no light at all would lose the game's red.
pub const VEINS: f64 = 40.0;
/// The most a dull picture's differences are raised by: its texels are 5 and 6 bits a channel, and more shows their steps.
const POWER_MOST: f64 = 4.0;
/// The mean light of the picture over the light its row sets (rt_glow.tsv, 300 cd/m2 for lava), so 60 cd/m2. The painted
/// small levels gave a ray 0.56 of the row's: 168 cd/m2, with which a sea of lava beside a wall put more light on it than the
/// sun does (Freezeflame, white there 110 cd/m2), and the stone went a flat pink. With 60 a wall that sees nothing but lava
/// in its lower half takes about a quarter of what the sun gives, warm near the shore and its own grey a few metres off.
pub const MEAN_LIGHT: f64 = 0.20;
/// The light a channel at 255 is, over its row's (rt_thick_lava.hlsli kLavaLightMost).
pub const LIGHT_MOST: f64 = 4.0;
/// Texels across the picture for one of the game's: its height bends light, and a height of straight ramps shows facets.
const FINER: usize = 2;
const MOST: usize = 512;
/// A map of fewer texels a way is a far model's stand-in for the picture (8 by 8 flat orange), not a picture.
const LEAST: usize = 64;
/// The colour of LavaSun's light taken together (linear, its red 1): what a far model's lava gives, so that it does not
/// turn from flat orange to red where the near one takes its place.
const FAR: [f64; 3] = [1.0, 0.21, 0.04];
/// A tint of the game's own over its picture is taken where it leaves a channel less than this of what it leaves the
/// strongest: gold laid on a green picture. A smaller one is only how the game's layers mix.
const TINTED: f64 = 0.5;

/// A picture for a lava.
#[derive(Clone, Debug, PartialEq)]
pub struct LavaPicture {
    pub size: [u32; 2],
    pub texels: Vec<[u8; 4]>,
}

fn linear(v: f64) -> f64 {
    if v <= 0.04045 { v / 12.92 } else { ((v + 0.055) / 1.055).powf(2.4) }
}

fn encoded(v: f64) -> f64 {
    if v <= 0.003_130_8 { v * 12.92 } else { 1.055 * v.powf(1.0 / 2.4) - 0.055 }
}

fn luma(c: [f64; 3]) -> f64 {
    0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]
}

/// A texel's place along one way, wrapped (0 clamp, 1 repeat, 2 mirror).
fn wrapped(i: i64, n: usize, mode: u8) -> usize {
    let n = n as i64;
    (match mode {
        1 => i.rem_euclid(n),
        2 => {
            let k = i.rem_euclid(2 * n);
            if k < n { k } else { 2 * n - 1 - k }
        }
        _ => i.clamp(0, n - 1),
    }) as usize
}

/// A cubic through four texels a way (Catmull-Rom: the texels themselves stay), `uv` 0 to 1 over the picture.
fn smooth(p: &Picture, uv: [f64; 2], wrap: [u8; 2]) -> [f64; 4] {
    let (x, y) = (uv[0] * p.width as f64 - 0.5, uv[1] * p.height as f64 - 0.5);
    let weights = |t: f64| [-0.5 * t + t * t - 0.5 * t * t * t, 1.0 - 2.5 * t * t + 1.5 * t * t * t, 0.5 * t + 2.0 * t * t - 1.5 * t * t * t, -0.5 * t * t + 0.5 * t * t * t];
    let (wx, wy) = (weights(x - x.floor()), weights(y - y.floor()));
    let mut out = [0.0; 4];
    for (j, wy) in wy.iter().enumerate() {
        let row = wrapped(y.floor() as i64 + j as i64 - 1, p.height, wrap[1]) * p.width;
        for (i, wx) in wx.iter().enumerate() {
            let t = p.texels[row + wrapped(x.floor() as i64 + i as i64 - 1, p.width, wrap[0])];
            (0..4).for_each(|c| out[c] += f64::from(t[c]) / 255.0 * wx * wy);
        }
    }
    out.map(|v| v.clamp(0.0, 1.0))
}

fn byte(v: f64) -> u8 {
    (v.clamp(0.0, 1.0) * 255.0).round() as u8
}

/// Light and height from a lava's colours (linear, `size` of them, repeated). None: one colour throughout.
pub fn of_colours(size: [usize; 2], light: &[[f64; 3]]) -> Option<Vec<[u8; 4]>> {
    let bright: Vec<f64> = light.iter().map(|&c| luma(c)).collect();
    let mut order = bright.clone();
    order.sort_by(f64::total_cmp);
    let share = |s: f64| order[((order.len() - 1) as f64 * s) as usize].max(1e-4);
    let (middle, line) = (share(0.5), share(0.99));
    if line < middle * 1.05 {
        return None;
    }
    // light = colour x brightness^(power - 1), so line over middle is (line/middle)^power.
    let power = (VEINS.ln() / (line / middle).ln()).clamp(1.0, POWER_MOST);
    let given: Vec<[f64; 3]> = light.iter().zip(&bright).map(|(c, b)| c.map(|v| v * (b / line).min(1.0).powf(power - 1.0))).collect();
    let mean = given.iter().map(|&c| luma(c)).sum::<f64>() / given.len() as f64;
    let over = MEAN_LIGHT / mean / LIGHT_MOST;
    // The height: plates where it is dark, their edges falling to the melt. By the encoded brightness, whose steps are the
    // eye's own, and smoothed over a texel of the game's: a shore, not a stair.
    let (low, high) = (encoded(share(0.10)), encoded(line));
    let raw: Vec<f64> = bright.iter().map(|&b| 1.0 - ((encoded(b) - low) / (high - low)).clamp(0.0, 1.0)).collect();
    let soft = blurred(&raw, size);
    Some(given.iter().zip(&soft).map(|(c, h)| [byte(encoded(c[0] * over)), byte(encoded(c[1] * over)), byte(encoded(c[2] * over)), byte(*h)]).collect())
}

/// A far model's: the light of a lava taken together, level.
fn far() -> LavaPicture {
    let over = MEAN_LIGHT / luma(FAR) / LIGHT_MOST;
    let c = FAR.map(|v| byte(encoded(v * over)));
    LavaPicture { size: [4, 4], texels: vec![[c[0], c[1], c[2], 176]; 16] }
}

/// A soft mean over the five texels about each, both ways, repeated.
fn blurred(v: &[f64], [w, h]: [usize; 2]) -> Vec<f64> {
    const TAPS: [f64; 5] = [1.0 / 16.0, 4.0 / 16.0, 6.0 / 16.0, 4.0 / 16.0, 1.0 / 16.0];
    let pass = |v: &[f64], dx: i64, dy: i64| -> Vec<f64> {
        (0..w * h)
            .map(|n| {
                let (x, y) = ((n % w) as i64, (n / w) as i64);
                TAPS.iter().zip(-2i64..).map(|(t, k)| t * v[wrapped(y + k * dy, h, 1) * w + wrapped(x + k * dx, w, 1)]).sum()
            })
            .collect()
    };
    pass(&pass(v, 1, 0), 0, 1)
}

/// What the game's art leaves of each channel of the picture over it as a whole, the one it draws strongest 1.
fn tint(art: &Art, own: &Picture) -> [f64; 3] {
    const POINTS: usize = 32;
    let (mut drawn, mut plain) = ([0.0; 3], [0.0; 3]);
    for n in 0..POINTS * POINTS {
        let q = [(n % POINTS) as f64 + 0.5, (n / POINTS) as f64 + 0.5].map(|v| v / POINTS as f64);
        let (held, _) = art.sample(&|f| art.laid.picture(art.m, f.map).map_or([1.0; 4], |(p, wrap)| p.at(q, wrap)), [[1.0; 4]; 2]);
        let texel = own.at(q, [1, 1]);
        for c in 0..3 {
            drawn[c] += linear(held[c].clamp(0.0, 1.0));
            plain[c] += linear(texel[c]);
        }
    }
    let left: [f64; 3] = std::array::from_fn(|c| drawn[c] / plain[c].max(1e-6));
    // Against the channel the game draws strongest: a layer added to a weak channel (orange over a red picture) is no tint.
    let first = (0..3).max_by(|&a, &b| drawn[a].total_cmp(&drawn[b])).unwrap_or(0);
    std::array::from_fn(|c| if left[c] < TINTED * left[first] { left[c] / left[first] } else { 1.0 })
}

/// The picture of a lava whose colour map is the material's map `base` (a map that is no picture, or none: a far model's).
pub fn of(laid: &Laid, material: usize, split: &Split, base: Option<u8>) -> LavaPicture {
    let m = &laid.ir.materials[material];
    let Some((own, wrap)) = base.and_then(|b| laid.picture(m, b)).filter(|(p, _)| p.varies() && p.width >= LEAST && p.height >= LEAST) else { return far() };
    let tint = tint(&Art { laid, m, split }, own);
    let size = [own.width, own.height].map(|n| (n * FINER).min(MOST).next_multiple_of(4));
    let mut light = Vec::with_capacity(size[0] * size[1]);
    for y in 0..size[1] {
        for x in 0..size[0] {
            let at = smooth(own, [(x as f64 + 0.5) / size[0] as f64, (y as f64 + 0.5) / size[1] as f64], wrap);
            light.push(std::array::from_fn(|c| linear(at[c]) * tint[c]));
        }
    }
    of_colours(size, &light).map_or_else(far, |texels| LavaPicture { size: size.map(|v| v as u32), texels })
}

#[cfg(test)]
mod tests {
    use super::*;
    use super::super::texture;

    /// Red melt with a yellow line every eighth column and a dark plate between, 64 by 64.
    fn painted() -> ([usize; 2], Vec<[f64; 3]>) {
        let colour = |n: usize| match n % 64 % 8 {
            0 => [1.0, 0.85, 0.3],
            1 | 7 => [0.9, 0.3, 0.02],
            3..=5 => [0.45, 0.02, 0.0],
            _ => [0.7, 0.08, 0.0],
        };
        ([64, 64], (0..64 * 64).map(|n| colour(n).map(linear)).collect())
    }

    fn mean_light(texels: &[[u8; 4]]) -> f64 {
        texels.iter().map(|t| luma([t[0], t[1], t[2]].map(|v| linear(f64::from(v) / 255.0)))).sum::<f64>() / texels.len() as f64 * LIGHT_MOST
    }

    /// The light is the art's, its lines VEINS times its middle, and every smaller level gives the same light: a pool far off is
    /// as bright as one near. Levels weighted by the height (made_record), and the game's painted ones, are refused.
    #[test]
    fn a_pool_gives_one_light_near_and_far() {
        let (size, colours) = painted();
        let texels = of_colours(size, &colours).unwrap();
        let light = |x: usize| luma([0, 1, 2].map(|c| linear(f64::from(texels[x][c]) / 255.0)));
        let ratio = light(0) / light(2);
        assert!((ratio / VEINS - 1.0).abs() < 0.15, "the lines give {ratio:.1} times the middle's light");
        let worst = |record: Vec<u8>| {
            texture::record_levels(&record).unwrap().iter().map(|(_, _, t)| (mean_light(t) / MEAN_LIGHT - 1.0).abs()).fold(0.0, f64::max)
        };
        let held = worst(texture::glow_record(64, 64, texels.clone()).unwrap());
        assert!(held < 0.10, "a level is off the light by {held:.3}");
        let weighted = worst(texture::made_record(64, 64, texels.clone()).unwrap());
        assert!(weighted > 0.2, "levels weighted by the height pass: {weighted:.3}");
        let flat = mean_light(&[[255, 137, 0, 255]]) / MEAN_LIGHT;
        assert!((flat - 1.0).abs() > 0.2, "the game's painted last level passes: {flat:.3}");
    }

    /// The height is the art's: the line is the lowest place of its way across, the dark plate the highest, and it falls
    /// from one to the other without turning back. A height the other way up is refused.
    #[test]
    fn the_height_follows_the_lines_of_the_picture() {
        let (size, colours) = painted();
        let texels = of_colours(size, &colours).unwrap();
        let right = |h: &dyn Fn(usize) -> i32| (64 * 9 + 8..64 * 9 + 12).all(|n| h(n + 1) >= h(n)) && h(64 * 9 + 12) - h(64 * 9 + 8) > 100;
        assert!(right(&|n| i32::from(texels[n][3])));
        assert!(!right(&|n| 255 - i32::from(texels[n][3])), "a height upside down passes");
    }

    /// One colour is no picture, and the far model's stand-in gives the near one's light.
    #[test]
    fn a_far_lava_gives_the_near_ones_light() {
        assert!(of_colours([4, 4], &[[1.0, 0.5, 0.0]; 16]).is_none());
        let light = mean_light(&far().texels) / MEAN_LIGHT;
        assert!((light - 1.0).abs() < 0.03, "the far lava gives {light:.3} of it");
    }

    /// The tracer opens the picture by the same light (rt_thick_lava.hlsli).
    #[test]
    fn the_shader_reads_the_pictures_light() {
        let shader = include_str!("../../../../runtime/shaders/rt/rt_thick_lava.hlsli");
        assert!(shader.contains(&format!("kLavaLightMost = {LIGHT_MOST:.1}f;")));
        assert!(!shader.contains(&format!("kLavaLightMost = {:.1}f;", LIGHT_MOST * 2.0)));
    }

    /// Every lava's picture from the game's own models, beside the drawn art, for the eye: MODEL-MATERIAL.ppm (light at its gain
    /// over 4, and height), and a line each on what they hold.
    #[test]
    #[ignore = "NEBULA_MODELS names the models' folder and NEBULA_LAVA the folder it writes"]
    fn every_lava_is_drawn() {
        let (Some(folder), Some(out)) = (std::env::var_os("NEBULA_MODELS"), std::env::var_os("NEBULA_LAVA")) else { panic!("NEBULA_MODELS and NEBULA_LAVA") };
        let tables = super::super::census_invariants::shipped().unwrap();
        let mut files: Vec<_> = std::fs::read_dir(folder).unwrap().map(|f| f.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "bdl")).collect();
        files.sort();
        for path in files {
            let model = path.file_stem().unwrap().to_str().unwrap().to_ascii_lowercase();
            let Ok(ir) = super::super::hit_record::twins_read(&std::fs::read(&path).unwrap()).ok_or(()) else { continue };
            let Ok(laid) = Laid::new(&ir) else { continue };
            for (i, m) in ir.materials.iter().enumerate() {
                let Ok(split) = super::super::art_split::split(m) else { continue };
                let (signature, _) = laid.signature(m, &split);
                let Some(row) = tables.materials.row(signature, &model, &m.name) else { continue };
                if row.substance != "lava" || model.ends_with("bloom") {
                    continue;
                }
                let base = super::super::rt_measure::base_coordinate(m);
                let map = m.stages.iter().find(|s| s.map != 0xFF && s.coord + 1 == base).map_or(0, |s| s.map);
                let p = of(&laid, i, &split, Some(map));
                let art = Art { laid: &laid, m, split: &split };
                println!("{model}/{} map {map} coordinate {base} {}x{} tint {:.2?}", m.name, p.size[0], p.size[1], laid.picture(m, map).map(|(own, _)| tint(&art, own)));
                let mut ppm = format!("P6 {} {} 255\n", p.size[0] * 2, p.size[1]).into_bytes();
                for row in p.texels.chunks(p.size[0] as usize) {
                    let shown = |v: u8| (encoded((linear(f64::from(v) / 255.0) * LIGHT_MOST / 4.0).min(1.0)) * 255.0) as u8;
                    row.iter().for_each(|t| ppm.extend([shown(t[0]), shown(t[1]), shown(t[2])]));
                    row.iter().for_each(|t| ppm.extend([t[3]; 3]));
                }
                std::fs::write(std::path::Path::new(&out).join(format!("{model}-{}.ppm", m.name.replace([':', '(', ')'], "_"))), ppm).unwrap();
            }
        }
    }
}
