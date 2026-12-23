// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
use super::*;
use crate::cook::texture::Image;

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
    let field = Field { size: [SIDE; 2], again: [true; 2] };
    let of: Vec<C3> = texels.iter().map(|t| [0, 1, 2].map(|k| f32::from(t[k]) / STEP[k])).collect();
    let (_, beat) = field.comb(&of, &of);
    (squares(&beat).iter().sum::<f32>() / beat.len() as f32).sqrt()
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
#[test]
fn the_same_on_every_machine() {
    let of = |t: Vec<[u8; 4]>| texture::xxh64(cleaned(&t, [true, false]).as_flattened());
    let now = [of(picture(deck)), of(picture(|x, y| [0, 1, 2].map(|k| 90.0 + x as f32 + ordered(x, y, (x % 8) as f32 / 8.0) * STEP[k])))];
    assert_eq!(now, GOLDEN, "{now:#x?}");
}
const GOLDEN: [u64; 2] = [0x6917_62b5_1f92_5db5, 0x8137_ea73_a6c6_f02f];

/// Every picture of the game's models (NEBULA_MODELS): how many hold dither, what they cost, and that none moved past its
/// step. With NEBULA_UNDITHER, a folder, the raw texels before and after of each.
#[test]
#[ignore = "NEBULA_MODELS names the models' folder"]
fn the_games_pictures() {
    let folder = std::env::var_os("NEBULA_MODELS").expect("NEBULA_MODELS");
    let out = std::env::var_os("NEBULA_UNDITHER").map(std::path::PathBuf::from);
    let mut files: Vec<_> = std::fs::read_dir(folder).unwrap().map(|f| f.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "bdl" || e == "bmd")).collect();
    files.sort();
    if let Some(out) = &out {
        std::fs::create_dir_all(out).unwrap();
    }
    let next = std::sync::atomic::AtomicUsize::new(0);
    // A picture's name and model; its size, format, how many texels moved, the most, and its record's bytes.
    type Told = std::collections::BTreeMap<u64, (String, u32, u32, u8, f64, u8, usize)>;
    let told = Mutex::new((Told::new(), std::collections::BTreeSet::new()));
    let start = std::time::Instant::now();
    std::thread::scope(|scope| {
        for _ in 0..std::thread::available_parallelism().map_or(4, |n| n.get()) {
            scope.spawn(|| while let Some(file) = files.get(next.fetch_add(1, std::sync::atomic::Ordering::Relaxed)) {
                let Some(ir) = crate::cook::hit_record::twins_read(&std::fs::read(file).unwrap()) else { continue };
                for t in &ir.textures {
                    let Some(record) = ir.records.get(t.record).filter(|r| r.len() > texture::HEADER) else { continue };
                    told.lock().unwrap().1.insert(texture::xxh64(record));
                    let Some(one) = of(record, [t.wrap_s, t.wrap_t]) else { continue };
                    let (w, h, was) = texture::record_level0(record).unwrap();
                    let apart = |a: &[u8; 4], b: &[u8; 4]| (0..3).map(|k| a[k].abs_diff(b[k])).max().unwrap();
                    let moves: Vec<u8> = was.iter().zip(&one.picture.texels).map(|(a, b)| apart(a, b)).collect();
                    let share = moves.iter().filter(|&&m| m >= MOVED).count() as f64 / moves.len() as f64;
                    let name = format!("{} {}", t.name, file.file_stem().unwrap().to_str().unwrap());
                    if let Some(out) = &out {
                        let path = out.join(format!("{}-{:016x}-{w}x{h}.rgba", t.name.replace(['/', '?', '*', ':', '<', '>', '|', '"', '\\'], "_"), one.hash));
                        std::fs::write(path, [was.as_flattened(), one.picture.texels.as_flattened()].concat()).unwrap();
                    }
                    told.lock().unwrap().0.entry(one.hash).or_insert((name, w, h, record[texture::FORMAT_AT], share, moves.into_iter().max().unwrap(), one.record.len()));
                }
            });
        }
    });
    let (told, all) = told.into_inner().unwrap();
    println!("{} of {} pictures hold dither; {:.1} MB; {:.0} s", told.len(), all.len(), told.values().map(|t| t.6).sum::<usize>() as f64 / 1e6, start.elapsed().as_secs_f64());
    let mut order: Vec<_> = told.values().collect();
    order.sort_by(|a, b| (b.4 * f64::from(b.1 * b.2)).total_cmp(&(a.4 * f64::from(a.1 * a.2))));
    for t in &order {
        println!("{}\t{}x{}\tformat {}\t{:.3}\tmost {}", t.0, t.1, t.2, t.3, t.4, t.5);
        let step = step_of(Format::from_code(u32::from(t.3)).unwrap()).unwrap().0;
        assert!(f32::from(t.5) <= 1.5 * step[0] + 1.0, "{} moved a texel by {}", t.0, t.5);
    }
    assert!(order.iter().any(|t| t.0.starts_with("nomalfloormip ")), "the deck of the Dreadnought still holds its squares");
    assert!(order.iter().filter(|t| t.4 > 0.05).all(|t| !["MarioFace ", "TH_snow ", "KS_Carpet ", "wood06L ", "rockS "].iter().any(|n| t.0.starts_with(n))), "a face, snow, carpet, wood or rock lost its grain");
}
