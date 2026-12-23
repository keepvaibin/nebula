// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! Lava's own picture, for the tracer (rt_thick.hlsli, rt_thick_lava.hlsli): how much light each place of a lava gives, and
//! how high its crust stands there, both read from the game's own picture.
//!
//! The game draws lava as a bright red picture with yellow lines, all of it within one screen's brightness, and its smaller
//! levels are painted flat orange (LavaSun: means 207 26 4 at the first, 255 137 0 at the last), so a pool a little way
//! off was a flat yellow plate. Here the picture keeps the colour the game draws in the mean, its lines are lifted over it and
//! its dark places lowered (melt in the hollows, a cooler skin between), and the smaller levels are the true means of that
//! light (texture.rs glow_record), so a pool looks the same near and far, and the light it casts is the light it shows.
//!
//! rgb: the light over the light its row sets, in LIGHT_MOST-ths. Alpha: the height, 255 the plates, low the melt in the cracks.

use super::art_split::Split;
use super::debake::V3;
use super::debake_map::{Art, Laid, Picture};

/// A place's light is its colour times this power of its brightness, less one: how much further apart its lines and its
/// skins stand than the game draws them. A choice for the eye; the mean stays the game's.
const POWER: f64 = 1.6;
/// The light of what the game draws as white, over the light a lava's row sets (rt_glow.tsv: 300 cd/m2): the stage's own
/// white is about 100 cd/m2, so a lava gives the colour it is drawn in, and no more.
pub const WHITE: f64 = 1.0 / 3.0;
/// The light a channel at 255 is, over its row's.
pub const LIGHT_MOST: f64 = 1.0;
/// The same over the stage's white (rt_thick_lava.hlsli kLavaShown).
pub const SHOWN: f64 = LIGHT_MOST / WHITE;
/// Texels across the picture for one of the game's: its height bends light, and a height of straight ramps shows facets.
const FINER: usize = 2;
const MOST: usize = 512;
/// A map of fewer texels a way is a far model's stand-in for the picture (8 by 8 flat orange), not a picture.
const LEAST: usize = 64;
/// What a far model's plain lava is drawn as (linear): the near models' mean, so that no pool turns from flat yellow to red
/// where the near one takes its place.
const FAR: V3 = [0.30, 0.017, 0.001];
/// How much further than the picture as a whole one channel may be raised to the game's mean: past it the channel is a layer
/// of the game's own over the picture, and is added.
const RAISED: f64 = 1.5;
/// The most green a place has to its red: a hot melt is yellow at the most, and a green raised over it reads as slime.
const YELLOW: f64 = 0.8;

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

/// Light and height from a lava's picture (linear, `size` of it, repeated) and the mean the game draws it in. None: one
/// colour throughout.
pub fn of_colours(size: [usize; 2], light: &[V3], drawn: V3) -> Option<Vec<[u8; 4]>> {
    let bright: Vec<f64> = light.iter().map(|&c| luma(c)).collect();
    let mut order = bright.clone();
    order.sort_by(f64::total_cmp);
    let share = |s: f64| order[((order.len() - 1) as f64 * s) as usize].max(1e-4);
    let (middle, line) = (share(0.5), share(0.99));
    if line < middle * 1.05 {
        return None;
    }
    let given: Vec<V3> = light.iter().zip(&bright).map(|(c, b)| c.map(|v| v * (b / line).min(1.0).powf(POWER - 1.0))).collect();
    let mean = |of: &[V3], c: usize| of.iter().map(|v| v[c]).sum::<f64>() / of.len() as f64;
    let most = luma(drawn) / luma(std::array::from_fn(|c| mean(&given, c))) * RAISED;
    let gain: V3 = std::array::from_fn(|c| (drawn[c] / mean(&given, c).max(1e-6)).min(most));
    // What is left of a channel follows the picture's brightness, as a layer over all of it.
    let grey = given.iter().map(|&v| luma(v)).sum::<f64>() / given.len() as f64;
    let over: V3 = std::array::from_fn(|c| (drawn[c] - gain[c] * mean(&given, c)).max(0.0) / grey);
    // The height: plates where it is dark, their edges falling to the melt. By the encoded brightness, whose steps are the
    // eye's own, and smoothed over a texel of the game's: a shore, not a stair.
    let (low, high) = (encoded(share(0.10)), encoded(line));
    let raw: Vec<f64> = bright.iter().map(|&b| 1.0 - ((encoded(b) - low) / (high - low)).clamp(0.0, 1.0)).collect();
    let soft = blurred(&raw, size);
    let shown = |v: f64| byte(encoded(v * WHITE / LIGHT_MOST));
    Some(
        given
            .iter()
            .zip(&soft)
            .map(|(v, h)| {
                let [red, green, blue]: V3 = std::array::from_fn(|c| v[c] * gain[c] + luma(*v) * over[c]);
                [shown(red), shown(green.min(red * YELLOW)), shown(blue), byte(*h)]
            })
            .collect(),
    )
}

/// One colour, level.
fn plain(drawn: V3) -> LavaPicture {
    let c = drawn.map(|v| byte(encoded(v * WHITE / LIGHT_MOST)));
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

/// A melt that is washed out: King Kaliente's sea is drawn pale under a second model that lays its orange over it, and that
/// one is not traced. It keeps its red and takes the orange its glow row names (rt_glow.tsv otakingmagma).
fn melt(drawn: V3) -> V3 {
    if drawn[1].min(drawn[2]) > 0.5 * drawn[0] { [drawn[0], drawn[0] * 0.4, drawn[0] * 0.1] } else { drawn }
}

/// The colour the game draws a lava in, linear, the mean over its area.
fn drawn_mean(art: &Art, material: usize) -> V3 {
    let (points, _) = art.points(material, 4096);
    let mut sum = [0.0; 3];
    for (shape, at) in &points {
        let shown = art.show(*shape, at, false);
        (0..3).for_each(|c| sum[c] += linear(shown[c].clamp(0.0, 1.0)) / points.len() as f64);
    }
    sum
}

/// The picture of a lava whose colour map is the material's map `base` (a map that is no picture, or none: a far model's).
pub fn of(laid: &Laid, material: usize, split: &Split, base: Option<u8>) -> LavaPicture {
    let m = &laid.ir.materials[material];
    let Some((own, wrap)) = base.and_then(|b| laid.picture(m, b)).filter(|(p, _)| p.varies() && p.width >= LEAST && p.height >= LEAST) else { return plain(FAR) };
    let drawn = melt(drawn_mean(&Art { laid, m, split }, material));
    let size = [own.width, own.height].map(|n| (n * FINER).min(MOST).next_multiple_of(4));
    let mut light = Vec::with_capacity(size[0] * size[1]);
    for y in 0..size[1] {
        for x in 0..size[0] {
            let at = smooth(own, [(x as f64 + 0.5) / size[0] as f64, (y as f64 + 0.5) / size[1] as f64], wrap);
            light.push([linear(at[0]), linear(at[1]), linear(at[2])]);
        }
    }
    of_colours(size, &light, drawn).map_or_else(|| plain(drawn), |texels| LavaPicture { size: size.map(|v| v as u32), texels })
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

    const DRAWN: V3 = [0.5, 0.09, 0.01];
    /// Of what the game draws, 1 all of it.
    fn mean_light(texels: &[[u8; 4]]) -> f64 {
        texels.iter().map(|t| luma([t[0], t[1], t[2]].map(|v| linear(f64::from(v) / 255.0)))).sum::<f64>() / texels.len() as f64 * LIGHT_MOST / WHITE / luma(DRAWN)
    }

    /// The light is the art's in the mean, its lines further over its middle, and every smaller level gives the same: a pool far off is
    /// as bright as one near. Levels weighted by the height (made_record), and the game's painted ones, are refused.
    #[test]
    fn a_pool_gives_one_light_near_and_far() {
        let (size, colours) = painted();
        let texels = of_colours(size, &colours, DRAWN).unwrap();
        let light = |x: usize| luma([0, 1, 2].map(|c| linear(f64::from(texels[x][c]) / 255.0)));
        let ratio = light(0) / light(2);
        let game = luma(colours[0]) / luma(colours[2]);
        assert!(ratio > 1.8 * game && ratio < 6.0 * game, "the lines give {ratio:.1} times the middle's light, the game's {game:.1}");
        let worst = |record: Vec<u8>| {
            texture::record_levels(&record).unwrap().iter().map(|(_, _, t)| (mean_light(t) - 1.0).abs()).fold(0.0, f64::max)
        };
        let held = worst(texture::glow_record(64, 64, texels.clone()).unwrap());
        assert!(held < 0.10, "a level is off the light by {held:.3}");
        let weighted = worst(texture::made_record(64, 64, texels.clone()).unwrap());
        assert!(weighted > 0.2, "levels weighted by the height pass: {weighted:.3}");
        let flat = mean_light(&[[255, 137, 0, 255]]);
        assert!((flat - 1.0).abs() > 0.2, "the game's painted last level passes: {flat:.3}");
    }

    /// The height is the art's: the line is the lowest place of its way across, the dark plate the highest, and it falls
    /// from one to the other without turning back. A height the other way up is refused.
    #[test]
    fn the_height_follows_the_lines_of_the_picture() {
        let (size, colours) = painted();
        let texels = of_colours(size, &colours, DRAWN).unwrap();
        let right = |h: &dyn Fn(usize) -> i32| (64 * 9 + 8..64 * 9 + 12).all(|n| h(n + 1) >= h(n)) && h(64 * 9 + 12) - h(64 * 9 + 8) > 100;
        assert!(right(&|n| i32::from(texels[n][3])));
        assert!(!right(&|n| 255 - i32::from(texels[n][3])), "a height upside down passes");
    }

    /// The mean colour is the game's, channel by channel, also where the game lays a layer over a picture that has none of its
    /// colour; and one colour is no picture.
    #[test]
    fn the_mean_colour_is_the_games() {
        let (size, colours) = painted();
        let mean = |t: &[[u8; 4]]| -> V3 { std::array::from_fn(|c| t.iter().map(|t| linear(f64::from(t[c]) / 255.0)).sum::<f64>() / t.len() as f64 * LIGHT_MOST / WHITE) };
        let right = |t: &[[u8; 4]], drawn: V3| (0..3).all(|c| (mean(t)[c] - drawn[c]).abs() < 0.2 * drawn[c].max(0.05));
        for drawn in [DRAWN, [0.5, 0.25, 0.02], [0.3, 0.1, 0.1]] {
            let texels = of_colours(size, &colours, drawn).unwrap();
            assert!(right(&texels, drawn), "{drawn:?}: {:?}", mean(&texels));
            assert!(texels.iter().all(|t| t[1] <= t[0]), "no green lava");
        }
        assert!(!right(&of_colours(size, &colours, DRAWN.map(|v| v * 0.7)).unwrap(), DRAWN), "a lava a third darker passes");
        assert!(right(&plain(DRAWN).texels, DRAWN));
        // The game's own colours: King Kaliente's sea turns orange; Bowser's lava, the sun's purple half and a red pool stay.
        assert_eq!(melt([0.869, 0.722, 0.625]), [0.869, 0.869 * 0.4, 0.869 * 0.1]);
        for own in [[0.673, 0.427, 0.070], [0.307, 0.094, 0.189], DRAWN] {
            assert_eq!(melt(own), own);
        }
        assert!(of_colours([4, 4], &[[1.0, 0.5, 0.0]; 16], DRAWN).is_none());
    }

    /// The tracer opens the picture by the same light (rt_thick_lava.hlsli).
    #[test]
    fn the_shader_reads_the_pictures_light() {
        let shader = include_str!("../../../../runtime/shaders/rt/rt_thick_lava.hlsli");
        assert!(shader.contains(&format!("kLavaShown = {SHOWN:.1}f;")));
        assert!(!shader.contains(&format!("kLavaShown = {:.1}f;", SHOWN * 2.0)));
    }

    /// Every lava's picture from the game's own models, beside the drawn art, for the eye: MODEL-MATERIAL.ppm (its light, white at
    /// one and a half times the screen's, and its height), and a line each: the mean the game draws and the picture's, their
    /// ratio, and the picture's tenth, middle and brightest hundredth.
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
                let drawn = drawn_mean(&Art { laid: &laid, m, split: &split }, i);
                let at = |c: usize| {
                    let mut all: Vec<f64> = p.texels.iter().map(|t| linear(f64::from(t[c]) / 255.0) * LIGHT_MOST / WHITE).collect();
                    all.sort_by(f64::total_cmp);
                    [all.iter().sum::<f64>() / all.len() as f64, all[all.len() / 10], all[all.len() / 2], all[all.len() * 99 / 100]]
                };
                let (red, green, blue) = (at(0), at(1), at(2));
                let of = |n: usize| [red[n], green[n], blue[n]];
                println!("LAVA\t{model}/{}\t{:.3?}\t{:.3?}\t{:.2}\t{:.3?}\t{:.3?}\t{:.3?}\t{}", m.name, drawn, of(0), luma(of(0)) / luma(drawn).max(1e-6), of(1), of(2), of(3), p.size[0]);
                let mut ppm = format!("P6 {} {} 255\n", p.size[0] * 2, p.size[1]).into_bytes();
                for row in p.texels.chunks(p.size[0] as usize) {
                    let shown = |v: u8| (encoded((linear(f64::from(v) / 255.0) * LIGHT_MOST / WHITE / 1.5).min(1.0)) * 255.0) as u8;
                    row.iter().for_each(|t| ppm.extend([shown(t[0]), shown(t[1]), shown(t[2])]));
                    row.iter().for_each(|t| ppm.extend([t[3]; 3]));
                }
                std::fs::write(std::path::Path::new(&out).join(format!("{model}-{}.ppm", m.name.replace([':', '(', ')'], "_"))), ppm).unwrap();
            }
        }
    }
}
