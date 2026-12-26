// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
use super::*;
use crate::cook::texture::Image;

#[path = "undither_plain.rs"]
mod plain;

const SIDE: usize = 64;
const STEP: C3 = [255.0 / 31.0, 255.0 / 63.0, 255.0 / 31.0];

fn picture(of: impl Fn(usize, usize) -> C3) -> Vec<[u8; 4]> {
    (0..SIDE * SIDE)
        .map(|i| {
            let c = of(i % SIDE, i / SIDE).map(|v| v.round().clamp(0.0, 255.0) as u8);
            [c[0], c[1], c[2], 255]
        })
        .collect()
}

fn cleaned(texels: &[[u8; 4]], again: [bool; 2]) -> Vec<[u8; 4]> {
    level(texels, [SIDE; 2], again, STEP, 1.0).unwrap()
}

/// A place's own number, 0 to 1, the same on every machine.
fn chance(x: usize, y: usize, salt: u64) -> f32 {
    let mut v = (x as u64) << 32 | (y as u64) << 8 | salt;
    v = (v ^ v >> 30).wrapping_mul(0xBF58_476D_1CE4_E5B9);
    v = (v ^ v >> 27).wrapping_mul(0x94D0_49BB_1331_11EB);
    ((v ^ v >> 31) >> 40) as f32 / (1u64 << 24) as f32
}

/// How far the texels of a channel lie from one another over a part of the picture.
fn spread(texels: &[[u8; 4]], part: impl Fn(usize, usize) -> bool) -> u8 {
    (0..3)
        .map(|k| {
            let v = || (0..texels.len()).filter(|i| part(i % SIDE, i / SIDE)).map(|i| texels[i][k]);
            v().max().unwrap() - v().min().unwrap()
        })
        .max()
        .unwrap()
}

/// The strength, in steps, of the pattern of period two and four (`comb`) in a picture.
fn beat(texels: &[[u8; 4]]) -> f32 {
    let field = plain::Field { size: [SIDE; 2], again: [true; 2] };
    let of: Vec<C3> = texels.iter().map(|t| [0, 1, 2].map(|k| f32::from(t[k]) / STEP[k])).collect();
    let (_, beat) = field.comb(&of, &of);
    (plain::squares(&beat).iter().sum::<f32>() / beat.len() as f32).sqrt()
}

/// Like the deck of the Dreadnought (ringbeamerrushplanet nomalfloormip): one blue, in squares of two or three texels
/// rounded to one side and the other by turns, to no beat of whole texels, and single texels in them.
fn deck(x: usize, y: usize) -> C3 {
    let turn = (x * 7 / 16 + y * 7 / 16) % 2 == 0;
    let texel = f32::from(u8::from(chance(x, y, 2) < 0.3));
    [71.0 + if turn { -1.5 } else { 1.5 } + texel, 94.0 + if turn { -1.0 } else { 1.0 }, 161.0 + if turn { 2.0 } else { -2.0 } - texel]
}

/// Ordered dither of one step: the four thresholds of a checker of two.
fn ordered(x: usize, y: usize, share: f32) -> f32 {
    let at = [[0.125, 0.625], [0.875, 0.375]][y % 2][x % 2];
    if share > at { 1.0 } else { 0.0 }
}

#[test]
fn a_flat_floor_of_rounded_blocks_is_one_colour() {
    let was = picture(deck);
    assert!(spread(&was, |_, _| true) >= 4, "the picture has no fault to take away");
    let now = cleaned(&was, [true; 2]);
    assert!(spread(&now, |_, _| true) <= 2, "squares left: {}", spread(&now, |_, _| true));
    for k in 0..3 {
        let mean = |t: &[[u8; 4]]| t.iter().map(|t| f64::from(t[k])).sum::<f64>() / t.len() as f64;
        assert!((mean(&was) - mean(&now)).abs() < 0.6, "the floor changed its colour");
    }
}

#[test]
fn ordered_dither_goes_and_the_relief_under_it_stays() {
    // Soft lumps some eight texels wide, under a checker as strong as they are.
    let lump = |x: usize, y: usize| {
        let at = |cx: usize, cy: usize| chance(cx % 8, cy % 8, 3);
        let (fx, fy) = ((x % 8) as f32 / 8.0, (y % 8) as f32 / 8.0);
        let (cx, cy) = (x / 8, y / 8);
        let row = |cy: usize| at(cx, cy) * (1.0 - fx) + at(cx + 1, cy) * fx;
        (row(cy) * (1.0 - fy) + row(cy + 1) * fy) * 14.0
    };
    let grain = |x: usize, y: usize| (chance(x, y, 4) - 0.5) * 6.0;
    let relief = picture(|x, y| [120.0 + lump(x, y) + grain(x, y); 3]);
    let was = picture(|x, y| [0, 1, 2].map(|k| 120.0 + lump(x, y) + grain(x, y) + (ordered(x, y, 0.5) - 0.5) * STEP[k]));
    let now = cleaned(&was, [true; 2]);
    assert!(beat(&was) > 0.7 && beat(&now) < 0.25 * beat(&was), "the checker: {} before, {} after", beat(&was), beat(&now));
    let off = |a: &[[u8; 4]]| a.iter().zip(&relief).map(|(a, b)| f64::from(a[1].abs_diff(b[1])).powi(2)).sum::<f64>().sqrt() / SIDE as f64;
    assert!(off(&now) < 1.6, "the relief lost its own: {} off it, {} before", off(&now), off(&was));
}

#[test]
fn what_is_more_than_a_step_keeps_every_texel() {
    // A floor of ordered dither with a painted line, a lone spot and a letter's bars.
    let ink = |x: usize, y: usize| (20..23).contains(&x) || (x, y) == (45, 11) || ((40..52).contains(&x) && (40..52).contains(&y) && (x % 6 < 2 || y % 11 == 0));
    let was = picture(|x, y| if ink(x, y) { [20.0, 24.0, 30.0] } else { [0, 1, 2].map(|k| [200.0, 180.0, 60.0][k] + ordered(x, y, 0.4) * STEP[k]) });
    let now = cleaned(&was, [true; 2]);
    for i in (0..was.len()).filter(|i| ink(i % SIDE, i / SIDE)) {
        assert!((0..3).all(|k| was[i][k].abs_diff(now[i][k]) <= 1), "ink at {},{}: {:?} was {:?}", i % SIDE, i / SIDE, now[i], was[i]);
    }
    assert!(spread(&was, |x, y| (4..14).contains(&x) && (24..36).contains(&y)) >= 4);
    assert!(spread(&now, |x, y| (4..14).contains(&x) && (24..36).contains(&y)) <= 1, "the floor beside it is still dithered");
}

#[test]
fn grain_and_faint_lines_are_left_alone() {
    // Snow, carpet: single texels a step and more apart, in no order.
    let snow = picture(|x, y| [0, 1, 2].map(|k| 215.0 + ((chance(x, y, 5) * 3.0).floor() - 1.0) * STEP[k]));
    // Wood: lines of one step, each its own width.
    let wood = picture(|x, _| [0, 1, 2].map(|k| 120.0 + (chance(x, 0, 6) * 1.99).floor() * STEP[k]));
    // Stone: a faint grain under a step, with a speck of three and a half steps in one texel of five. The grain alone could be
    // rounding; about the specks the picture is a drawn one, and all of it stays.
    let stone = picture(|x, y| {
        let speck = if chance(x, y, 8) < 0.2 { if chance(x, y, 9) < 0.5 { -3.5 } else { 3.5 } } else { 0.0 };
        [0, 1, 2].map(|k| 130.0 + ((chance(x, y, 7) - 0.5) * 0.7 + speck) * STEP[k])
    });
    for (name, was) in [("snow", snow), ("wood", wood), ("stone", stone)] {
        let now = cleaned(&was, [true; 2]);
        let moved = was.iter().zip(&now).filter(|(a, b)| (0..3).any(|k| a[k].abs_diff(b[k]) >= MOVED)).count();
        assert!((moved as f64) < 0.03 * was.len() as f64, "{name}: {moved} texels moved");
    }
}

/// Stone in blocks with joints: soft lumps, a grain of a step either way from texel to texel, and dark lines, in steps.
fn stone(x: usize, y: usize) -> f32 {
    if x % 32 < 2 || y % 24 < 2 {
        return -9.0;
    }
    let lump = (x as f32 * 0.31).sin() * (y as f32 * 0.23).sin();
    lump * 1.5 + (chance(x, y, 11) - 0.5) * 2.0
}

#[test]
fn a_checker_goes_whatever_its_strength_and_the_stone_under_it_stays() {
    let of = |v: f32| [0, 1, 2].map(|k| [130.0, 122.0, 110.0][k] + v * STEP[k]);
    let clean = picture(|x, y| of(stone(x, y)));
    // From half a step to the five steps of the disc's strongest, of single texels; and of squares of two.
    for (height, side) in [(0.5, 1), (1.0, 1), (2.5, 1), (0.6, 2), (0.9, 2)] {
        let was = picture(|x, y| of(stone(x, y) + if (x / side + y / side) % 2 == 0 { height } else { -height }));
        let now = cleaned(&was, [false; 2]);
        let kind = side - 1;
        assert!(patterned(&was, SIDE, SIDE)[kind] > 0.9, "height {height}, squares of {side}: no fault to take away: {:?}", patterned(&was, SIDE, SIDE));
        assert!(patterned(&now, SIDE, SIDE)[kind] < 0.07, "height {height}, squares of {side}: a pattern is left: {:?}", patterned(&now, SIDE, SIDE));
        let off = |a: &[[u8; 4]]| (a.iter().zip(&clean).map(|(a, b)| f64::from(a[1].abs_diff(b[1])).powi(2)).sum::<f64>() / a.len() as f64).sqrt() / f64::from(STEP[1]);
        assert!(off(&now) < 0.35, "height {height}, squares of {side}: the stone is {:.2} steps off its own, {:.2} before", off(&now), off(&was));
    }
}

/// Cobbles, bark, fallen leaves: most texels lie beside an edge of the drawing, and the checker runs on over all of them.
#[test]
fn a_checker_goes_where_the_drawing_is_all_edges() {
    let cobbles = |x: usize, y: usize| (chance((x + 3 * (y / 4 % 2)) / 6, y / 4, 31) - 0.5) * 24.0 + (chance(x, y, 32) - 0.5) * 1.5;
    let of = |v: f32| [0, 1, 2].map(|k| [120.0, 118.0, 110.0][k] + v * STEP[k]);
    for height in [0.9, 1.6] {
        let was = picture(|x, y| of(cobbles(x, y) + if (x + y) % 2 == 0 { height } else { -height }));
        let now = cleaned(&was, [false; 2]);
        let off = |a: &[[u8; 4]]| (0..a.len()).map(|i| (f32::from(a[i][1]) - of(cobbles(i % SIDE, i / SIDE))[1]) * if (i % SIDE + i / SIDE) % 2 == 0 { 1.0 } else { -1.0 }).sum::<f32>() / a.len() as f32 / STEP[1];
        assert!(off(&was) > 0.9 * height && off(&now).abs() < 0.2 * height, "height {height}: {:.2} steps of the checker are left of {:.2}", off(&now), off(&was));
    }
}

#[test]
fn grain_and_weave_as_strong_as_a_checker_keep_their_texels() {
    let of = |v: f32| [0, 1, 2].map(|k| 125.0 + v * STEP[k]);
    let drawn: [(&str, &dyn Fn(usize, usize, u64) -> f32); 8] = [
        ("grain", &|x, y, n| (chance(x, y, 20 + n) - 0.5) * 7.0),
        ("weave", &|x, y, n| if x % 4 == 0 || y % 4 == 0 { -2.5 } else { chance(x, y, 40 + n) * 2.5 }),
        ("hatching", &|x, y, n| if (x + 2 * y) % 5 < 2 { 2.5 } else { -chance(x, y, 60 + n) * 2.5 }),
        ("tiles of 5 by 3", &|x, y, n| if (x / 5 + y / 3) % 2 == 0 { 8.0 } else { -chance(x, y, 80 + n) * 2.5 }),
        ("faint tiles of 5 by 3", &|x, y, n| if (x / 5 + y / 3) % 2 == 0 { 4.0 } else { -chance(x, y, 80 + n) * 2.5 }),
        ("tiles of 3 by 3", &|x, y, n| if (x / 3 + y / 3) % 2 == 0 { 8.0 } else { -chance(x, y, 80 + n) * 2.5 }),
        ("faint tiles of 3 by 3", &|x, y, n| if (x / 3 + y / 3) % 2 == 0 { 4.0 } else { -chance(x, y, 80 + n) * 2.5 }),
        ("tiles of 7 by 5", &|x, y, n| if (x / 7 + y / 5) % 2 == 0 { 5.0 } else { -chance(x, y, 80 + n) * 2.5 }),
    ];
    for (name, draw) in drawn {
        let mut moved = 0;
        for n in 0..12 {
            let was = picture(|x, y| of(draw(x, y, n)));
            moved += was.iter().zip(&cleaned(&was, [true; 2])).filter(|(a, b)| (0..3).any(|k| a[k].abs_diff(b[k]) >= MOVED)).count();
        }
        assert!((moved as f64) < 0.01 * (12 * SIDE * SIDE) as f64, "{name}: {moved} texels of twelve pictures moved");
    }
}

#[test]
fn eight_bits_lose_a_checker_and_nothing_else() {
    let light = |x: usize, y: usize| 150.0 + (x as f32 * 0.2).sin() * 20.0 + (chance(x, y, 90) - 0.5) * 6.0;
    let (step, bound) = step_of(Format::I8).unwrap();
    let of = |t: &[[u8; 4]]| level(t, [SIDE; 2], [true; 2], step, bound).unwrap();
    let plain = picture(|x, y| [light(x, y); 3]);
    assert!(of(&plain).iter().zip(&plain).filter(|(a, b)| a[0].abs_diff(b[0]) >= MOVED).count() < SIDE * SIDE / 100, "a picture without a checker changed");
    let now = of(&picture(|x, y| [light(x, y) + if (x + y) % 2 == 0 { 4.0 } else { -4.0 }; 3]));
    assert!(now.iter().all(|t| t[3] == 255), "the alpha of a picture that has its own changed");
    let bright = |t: &[[u8; 4]]| -> Vec<[u8; 4]> { t.iter().map(|t| [t[0]; 4]).collect() };
    let was = bright(&picture(|x, y| [light(x, y) + if (x + y) % 2 == 0 { 4.0 } else { -4.0 }; 3]));
    assert!(of(&was) == bright(&now), "a picture of brightness alone kept the checker in its alpha");
    assert!(patterned(&now, SIDE, SIDE)[0] == 0.0 && now.iter().zip(&plain).all(|(a, b)| a[0].abs_diff(b[0]) <= 4), "the light under it is not what it was");
}

#[test]
fn no_texel_moves_by_more_than_its_step() {
    for (n, was) in [picture(deck), picture(|x, y| [0, 1, 2].map(|k| 90.0 + x as f32 + ordered(x, y, (x % 8) as f32 / 8.0) * STEP[k]))].iter().enumerate() {
        for (a, b) in was.iter().zip(&cleaned(was, [true, false])) {
            // Half a step more for the block's own level that is given back, one for the byte.
            assert!((0..3).all(|k| f32::from(a[k].abs_diff(b[k])) <= 1.5 * STEP[k] + 1.0), "picture {n}: {a:?} became {b:?}");
            assert_eq!(a[3], b[3]);
        }
    }
}

#[test]
fn a_repeat_has_no_seam_and_an_edge_knows_nothing_of_the_other() {
    let was = picture(|x, y| [0, 1, 2].map(|k| 90.0 + ordered(x, y, 0.4) * STEP[k] + if x % 16 < 8 { 1.0 } else { 3.0 }));
    let moved = |t: &[[u8; 4]]| -> Vec<[u8; 4]> { (0..t.len()).map(|i| t[(i / SIDE + 20) % SIDE * SIDE + (i % SIDE + 28) % SIDE]).collect() };
    let (now, then) = (moved(&cleaned(&was, [true; 2])), cleaned(&moved(&was), [true; 2]));
    assert!(now.iter().zip(&then).all(|(a, b)| (0..4).all(|k| a[k].abs_diff(b[k]) <= 1)), "a repeat's edge is a place like any other");
    // Two greys a step apart that meet at the picture's edge alone: a repeat settles them, an edge does not.
    let halves = picture(|x, _| [if x < 32 { 100.0 } else { 104.0 }; 3]);
    let changed = picture(|x, y| if x < 32 { [100.0; 3] } else { [104.0 + 90.0 * f32::from(u8::from(x > 60 && y % 7 == 0)); 3] });
    let (a, b) = (cleaned(&halves, [false; 2]), cleaned(&changed, [false; 2]));
    assert!((0..SIDE).all(|y| (0..8).all(|x| a[y * SIDE + x] == b[y * SIDE + x])), "the left edge saw the right one");
}

#[test]
fn brightness_alone_keeps_no_checker_in_its_alpha() {
    // Four bits of brightness (tiles of 8 by 8) are their own alpha. The cook's filter takes a strong checker out of the colour alone
    // (texture.rs remove_texel_checker), and the alpha's came back into the colour, which a block holds on one line with it: Z_RockA_00.
    let mut data = Vec::new();
    for tile in 0..SIDE * SIDE / 64 {
        for i in (0..64).step_by(2) {
            let four = |i: usize| {
                let (x, y) = (tile % (SIDE / 8) * 8 + i % 8, tile / (SIDE / 8) * 8 + i / 8);
                ((120.0 + 50.0 * (x as f32 * 0.15).sin() * (y as f32 * 0.11).cos() + stone(x, y) + if (x + y) % 2 == 0 { 12.0 } else { -12.0 }) / 17.0).round().clamp(0.0, 15.0) as u8
            };
            data.push(four(i) << 4 | four(i + 1));
        }
    }
    let record = texture::cook(&Image { format: Format::I4, width: SIDE as u32, height: SIDE as u32, levels: 1, data: &data, palette: None }).unwrap();
    let beat = |t: &[[u8; 4]], k: usize| -> f32 { t.iter().enumerate().map(|(i, t)| f32::from(t[k]) * if (i % SIDE + i / SIDE) % 2 == 0 { 1.0 } else { -1.0 }).sum::<f32>().abs() / t.len() as f32 };
    let was = texture::record_level0(&record).unwrap().2;
    assert!(beat(&was, 0) < 0.5 && beat(&was, 3) > 8.0, "the cook's own filter: colour {:.2}, alpha {:.2}", beat(&was, 0), beat(&was, 3));
    let made = of(&record, [1, 1]).expect("four bits are dithered");
    let packed = texture::record_level0(&made.record).unwrap().2;
    assert!(made.picture.texels.iter().all(|t| t[3] == t[0]), "its alpha is its brightness");
    assert!([0, 3].iter().all(|&k| beat(&packed, k) < 0.5), "packed: colour {:.2}, alpha {:.2}", beat(&packed, 0), beat(&packed, 3));
}

fn cooked(texels: &[[u8; 4]]) -> Vec<u8> {
    // RGB565, tiles of 4 by 4.
    let mut data = Vec::new();
    for tile in 0..SIDE * SIDE / 16 {
        for n in 0..16 {
            let (x, y) = (tile % (SIDE / 4) * 4 + n % 4, tile / (SIDE / 4) * 4 + n / 4);
            let t = texels[y * SIDE + x];
            data.extend_from_slice(&(u16::from(t[0] >> 3) << 11 | u16::from(t[1] >> 2) << 5 | u16::from(t[2] >> 3)).to_be_bytes());
        }
    }
    texture::cook(&Image { format: Format::Rgb565, width: SIDE as u32, height: SIDE as u32, levels: 1, data: &data, palette: None }).unwrap()
}

#[test]
fn a_record_is_made_once_and_only_where_there_is_dither() {
    // One texel in four: the cook itself flattens a plain checker of two colours (texture.rs flatten_texel_checker).
    let floor = cooked(&picture(|x, y| [0, 1, 2].map(|k| 90.0 + ordered(x, y, 0.2) * STEP[k])));
    let one = of(&floor, [1, 1]).expect("a dithered floor has a clean picture");
    assert!(Arc::ptr_eq(&one, &of(&floor, [1, 1]).unwrap()), "it is worked out once");
    texture::verify_record(&one.record).unwrap();
    assert_eq!(texture::record_level_count(&one.record), texture::record_level_count(&floor), "it has the levels the disc's has");
    for (w, h, texels) in texture::record_levels(&one.record).unwrap() {
        let ends = [0, 1, 2].map(|k: usize| [texels.iter().map(|t| t[k]).min().unwrap(), texels.iter().map(|t| t[k]).max().unwrap()]);
        assert!(ends.iter().all(|e| e[1] - e[0] <= 2), "a {w}x{h} level is not flat as it is stored: {ends:?}");
    }
    assert!(of(&cooked(&picture(|_, _| [90.0; 3])), [1, 1]).is_none(), "a flat picture has no dither");
    assert!(of(&cooked(&picture(|x, y| if (x / 5 + y / 3) % 2 == 0 { [30.0; 3] } else { [200.0; 3] })), [1, 1]).is_none(), "nor has a drawing");
    assert!(of(&one.record, [1, 1]).is_none(), "nor a picture the importer made");
}

/// The same bytes on every machine: these are of the first run, on a Mac.
/// By rows, with eight lanes and without, a picture's numbers are those of the plain rule, to the last bit.
#[test]
fn by_rows_and_texel_by_texel_give_the_same_numbers() {
    let sizes = [[8, 8], [16, 8], [8, 32], [12, 20], [36, 24], [64, 64], [72, 40], [128, 64]];
    let (mut moved, mut round) = (0, 0);
    for size @ [w, h] in sizes {
        for kind in 0..4u64 {
            for again in [[false; 2], [true, false], [false, true], [true; 2]] {
                round += 1;
                let bound = [0.0, 0.5, 0.625, 1.0][round % 4];
                // A slope in steps, dithered; the same with a drawing's edges; with grain; and squares of two texels.
                let d: Vec<C3> = (0..w * h)
                    .map(|i| {
                        let (x, y) = (i % w, i / w);
                        let slope = (x as f32 * 0.03 + y as f32 * 0.017) % 29.0 + if kind == 2 { chance(x, y, 21) * 2.0 } else { 0.0 };
                        let edge = if kind == 1 && (x / 7 + y / 5) % 2 == 0 { 6.0 } else { 0.0 };
                        let at = if kind == 3 { ordered(x / 2, y / 2, 0.5) } else { ordered(x, y, slope.fract()) };
                        [slope + edge, slope * 0.7, 30.0 - slope + edge].map(|v| (v.floor() + at).clamp(0.0, 31.0))
                    })
                    .collect();
                let was = plain::Field { size, again }.clean(&d, bound);
                moved += was.iter().zip(&d).filter(|(a, b)| a != b).count();
                let field = Field::new(size, again);
                for (field, name) in [(field, "as this processor has it"), (field.plain(), "plain")] {
                    let now = field.clean([0, 1, 2].map(|k: usize| d.iter().map(|c| c[k]).collect()), bound);
                    for (i, was) in was.iter().enumerate() {
                        assert!((0..3).all(|k| was[k] == now[k][i]), "{name}: {size:?} kind {kind} {again:?} bound {bound}, texel {i}: {was:?}");
                    }
                }
            }
        }
    }
    assert!(moved > 100_000, "{moved} texels moved: the pictures say little");
}

/// However many pictures are asked for, KNOWN_BYTES of them are held, and what was asked for last is among them.
#[test]
fn the_pictures_held_are_bounded() {
    let picture = |hash: u64, side: usize| Some(Arc::new(Clean { record: vec![0; side * side], hash, picture: Picture::new(side, side, vec![[hash as u8; 4]; side * side]) }));
    let mut known = Known::default();
    let first = (0, [true; 2]);
    known.put(first, picture(0, 64));
    for n in 1..400u64 {
        let made = if n % 5 == 0 { None } else { picture(n, [64, 128, 256][n as usize % 3]) };
        known.put((n, [false; 2]), made);
        assert!(known.bytes <= KNOWN_BYTES, "{} bytes held", known.bytes);
        assert_eq!(known.bytes, known.made.values().map(|e| e.1).sum::<usize>());
        assert_eq!(known.get(&(n, [false; 2])).expect("the last is held").map(|c| c.hash), (n % 5 != 0).then_some(n));
        assert_eq!(known.get(&first).expect("asked for again and again, it stays").map(|c| c.hash), Some(0));
    }
    assert!(known.get(&(1, [false; 2])).is_none() && known.made.len() > 20);
    // One that is larger than the store by itself is not held, and holds nothing up.
    known.put((1000, [false; 2]), picture(1000, 2048));
    assert!(known.bytes <= KNOWN_BYTES);
}

#[test]
fn the_same_on_every_machine() {
    let of = |t: Vec<[u8; 4]>| texture::xxh64(cleaned(&t, [true, false]).as_flattened());
    let now = [of(picture(deck)), of(picture(|x, y| [0, 1, 2].map(|k| 90.0 + x as f32 + ordered(x, y, (x % 8) as f32 / 8.0) * STEP[k])))];
    assert_eq!(now, GOLDEN, "{now:#x?}");
}
const GOLDEN: [u64; 2] = [0x6917_62b5_1f92_5db5, 0x0728_1534_610f_7769];

/// Measured apart from the cook: how many of a picture's squares of 16 texels hold a pattern of period two or four, three
/// levels high or more and six times over the periods beside it. The checker of single texels, and the others.
fn patterned(texels: &[[u8; 4]], w: usize, h: usize) -> [f64; 2] {
    const N: usize = 16;
    let turn = |n: usize| (n % N) as f64 / N as f64 * std::f64::consts::TAU;
    let window: Vec<f64> = (0..N).map(|n| 0.5 - 0.5 * turn(n).cos()).collect();
    let (mut found, mut all) = ([0usize; 2], 0usize);
    for (ty, tx) in (0..h / N).flat_map(|y| (0..w / N).map(move |x| (y, x))) {
        all += 1;
        let mut high = [false; 2];
        for k in 0..3 {
            let v = |x: usize, y: usize| f64::from(texels[(ty * N + y) * w + tx * N + x][k]);
            let mean = (0..N * N).map(|i| v(i % N, i / N)).sum::<f64>() / (N * N) as f64;
            let mut rows = [[[0.0f64; 2]; N]; N];
            for (y, row) in rows.iter_mut().enumerate() {
                for (f, to) in row.iter_mut().enumerate() {
                    for x in 0..N {
                        let at = (v(x, y) - mean) * window[x] * window[y];
                        *to = [to[0] + at * turn(f * x).cos(), to[1] - at * turn(f * x).sin()];
                    }
                }
            }
            let mut power = [[0.0f64; N]; N];
            for (fy, row) in power.iter_mut().enumerate() {
                for (fx, to) in row.iter_mut().enumerate() {
                    let sum = (0..N).fold([0.0; 2], |s, y| {
                        let ([re, im], (sin, cos)) = (rows[y][fx], turn(fy * y).sin_cos());
                        [s[0] + re * cos + im * sin, s[1] + im * cos - re * sin]
                    });
                    *to = sum[0] * sum[0] + sum[1] * sum[1];
                }
            }
            for (y, x) in [(8, 8), (0, 4), (0, 8), (4, 0), (4, 4), (4, 8), (4, 12), (8, 0), (8, 4)] {
                let beside = (0..25).filter(|n| n % 5 == 0 || n % 5 == 4 || n / 5 == 0 || n / 5 == 4).map(|n| power[(y + n / 5 + N - 2) % N][(x + n % 5 + N - 2) % N]).fold(0.0, f64::max);
                let alone = y % 8 == 0 && x % 8 == 0;
                let height = power[y][x].sqrt() * if alone { 1.0 } else { 2.0 } / (N * N / 4) as f64;
                high[usize::from((y, x) != (8, 8))] |= height >= 3.0 && power[y][x] > 6.0 * (beside + 0.5);
            }
        }
        (0..2).for_each(|n| found[n] += usize::from(high[n]));
    }
    found.map(|n| n as f64 / all.max(1) as f64)
}

/// Every picture of the game's models (NEBULA_MODELS): how many hold dither, what they cost, and that none moved past its
/// step.
#[test]
#[ignore = "NEBULA_MODELS names the models' folder"]
fn the_games_pictures() {
    let folder = std::env::var_os("NEBULA_MODELS").expect("NEBULA_MODELS");
    let mut files: Vec<_> = std::fs::read_dir(folder).unwrap().map(|f| f.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "bdl" || e == "bmd")).collect();
    files.sort();
    let next = std::sync::atomic::AtomicUsize::new(0);
    // A picture's name and model; its size, format, how many texels moved, the most, and its record's bytes.
    type Told = std::collections::BTreeMap<u64, (String, u32, u32, u8, f64, u8, usize)>;
    let told = Mutex::new((Told::new(), std::collections::BTreeMap::new()));
    let start = std::time::Instant::now();
    let spent = std::sync::atomic::AtomicU64::new(0);
    std::thread::scope(|scope| {
        for _ in 0..std::thread::available_parallelism().map_or(4, |n| n.get()) {
            scope.spawn(|| while let Some(file) = files.get(next.fetch_add(1, std::sync::atomic::Ordering::Relaxed)) {
                let Some(ir) = crate::cook::hit_record::twins_read(&std::fs::read(file).unwrap()) else { continue };
                for t in &ir.textures {
                    let Some(record) = ir.records.get(t.record).filter(|r| r.len() > texture::HEADER) else { continue };
                    let from = std::time::Instant::now();
                    let made = of(record, [t.wrap_s, t.wrap_t]);
                    spent.fetch_add(from.elapsed().as_micros() as u64, std::sync::atomic::Ordering::Relaxed);
                    let id = texture::xxh64(record);
                    if told.lock().unwrap().1.insert(id, (String::new(), [0.0; 2], [0.0; 2])).is_none() {
                        let (w, h, was) = texture::record_level0(record).unwrap();
                        let (w, h) = (w as usize, h as usize);
                        let before = patterned(&was, w, h);
                        // As it is stored, not as it was worked out: the blocks it is packed in brought one checker back (Z_RockA_00).
                        let after = made.as_ref().map_or(before, |one| patterned(&texture::record_level0(&one.record).unwrap().2, w, h));
                        let can = step_of(Format::from_code(u32::from(record[texture::FORMAT_AT])).unwrap()).is_some();
                        told.lock().unwrap().1.insert(id, (format!("{} {} {w}x{h}{}", t.name, file.file_stem().unwrap().to_str().unwrap(), if can { "" } else { " as stored" }), before, after));
                    }
                    let Some(one) = made else { continue };
                    let (w, h, was) = texture::record_level0(record).unwrap();
                    let apart = |a: &[u8; 4], b: &[u8; 4]| (0..3).map(|k| a[k].abs_diff(b[k])).max().unwrap();
                    let moves: Vec<u8> = was.iter().zip(&one.picture.texels).map(|(a, b)| apart(a, b)).collect();
                    let share = moves.iter().filter(|&&m| m >= MOVED).count() as f64 / moves.len() as f64;
                    let name = format!("{} {}", t.name, file.file_stem().unwrap().to_str().unwrap());
                    told.lock().unwrap().0.entry(one.hash).or_insert((name, w, h, record[texture::FORMAT_AT], share, moves.into_iter().max().unwrap(), one.record.len()));
                }
            });
        }
    });
    let (told, all) = told.into_inner().unwrap();
    println!("{} of {} pictures hold dither; {:.1} MB; {:.0} s, {:.0} s of one processor in the cook's own part", told.len(), all.len(), told.values().map(|t| t.6).sum::<usize>() as f64 / 1e6, start.elapsed().as_secs_f64(), spent.into_inner() as f64 / 1e6);
    for (n, what) in ["checker of single texels", "other pattern of two or four"].iter().enumerate() {
        let over = |v: &[f64; 2]| v[n] > 0.25;
        println!("{what}: {} pictures before, {} after", all.values().filter(|a| over(&a.1)).count(), all.values().filter(|a| over(&a.2)).count());
        all.values().filter(|a| over(&a.2)).for_each(|a| println!("LEFT {n} {}\t{:.2}\t{:.2}", a.0, a.1[n], a.2[n]));
    }
    assert!(!all.values().any(|a| a.2[0] > 0.25), "a checker of single texels is left");
    for name in ["Petari petari ", "wood00 deathpromenade2dplanet ", "TakoHei_Eye.3 takohei ", "ValveSwitchMask valveswitch ", "metalline seesawmovenutb "] {
        let one = all.values().find(|a| a.0.starts_with(name)).unwrap_or_else(|| panic!("{name}is not there"));
        assert!(one.2[1] >= 0.9 * one.1[1] && one.1[1] > 0.25, "{name}lost its weave or its lines: {:?}, {:?} before", one.2, one.1);
    }
    let mut order: Vec<_> = told.values().collect();
    order.sort_by(|a, b| (b.4 * f64::from(b.1 * b.2)).total_cmp(&(a.4 * f64::from(a.1 * a.2))));
    for t in &order {
        println!("{}\t{}x{}\tformat {}\t{:.3}\tmost {}", t.0, t.1, t.2, t.3, t.4, t.5);
        // The disc's strongest checker, white paper behind a sign (MirrorTex), stands 47 off its mean.
        assert!(t.5 <= 48, "{} moved a texel by {}", t.0, t.5);
    }
    assert!(order.iter().any(|t| t.0.starts_with("nomalfloormip ")), "the deck of the Dreadnought still holds its squares");
    assert!(order.iter().filter(|t| t.4 > 0.05).all(|t| !["MarioFace ", "TH_snow ", "KS_Carpet ", "wood06L ", "rockS "].iter().any(|n| t.0.starts_with(n))), "a face, snow, carpet, wood or rock lost its grain");
}
