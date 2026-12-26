use super::*;

/// A small linear congruential generator: the same blocks every run.
struct Blocks(u32);

impl Blocks {
    fn byte(&mut self) -> u8 {
        self.0 = self.0.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        (self.0 >> 24) as u8
    }
    /// An opaque CMPR block as the cook takes them (texture.rs blocks_opaque): a three-colour block has no index 3. Every
    /// fourth block's endpoints are near each other (the common case on the disc).
    fn next(&mut self, n: u32) -> [u8; 8] {
        let mut b: [u8; 8] = std::array::from_fn(|_| self.byte());
        if n % 4 == 0 {
            let c0 = u16::from_le_bytes([b[0], b[1]]);
            let c1 = c0 ^ (self.byte() as u16 & 0x0861);
            b[2..4].copy_from_slice(&c1.to_le_bytes());
        }
        let (c0, c1) = (u16::from_le_bytes([b[0], b[1]]), u16::from_le_bytes([b[2], b[3]]));
        if c0 <= c1 {
            for byte in &mut b[4..8] {
                *byte &= !(*byte & (*byte >> 1) & 0x55);
            }
        }
        b
    }
}

/// The largest difference of a channel between two blocks' texels, in 255ths.
fn most(a: &[[u8; 4]; 16], b: &[[u8; 4]; 16]) -> u32 {
    a.iter().zip(b).flat_map(|(x, y)| (0..3).map(move |c| x[c].abs_diff(y[c]) as u32)).max().unwrap()
}

// ---- an ASTC decoder written from the specification's general rules (block mode fields, integer sequence decoding,
// weight unquantization by its bit-replication formulas), for the subset the cook writes: 2D, one plane, one partition,
// CEM 8, 4x4 weights.

fn spec_decode(block: &[u8; 16]) -> [[u8; 4]; 16] {
    let bits = u128::from_le_bytes(*block);
    let bit = |n: u32| ((bits >> n) & 1) as u32;
    let field = |at: u32, count: u32| ((bits >> at) & ((1u128 << count) - 1)) as u32;
    assert_ne!(field(0, 2), 0, "block mode with bits 1:0 not 00");
    assert_eq!(field(2, 2), 0, "the 4x4 row of the block mode table");
    let r = bit(1) << 2 | bit(0) << 1 | bit(4);
    let h = bit(9);
    let (a, b) = (field(5, 2), field(7, 2));
    assert_eq!((b + 4, a + 2), (4, 4), "a 4x4 grid");
    assert_eq!(bit(10), 0, "one plane");
    // Weight levels by R and H: low precision 2, 3, 4, 5, 6, 8; high 10, 12, 16, 20, 24, 32.
    let levels = [[0, 0, 2, 3, 4, 5, 6, 8], [0, 0, 10, 12, 16, 20, 24, 32]][h as usize][r as usize];
    let (trits, quints, n) = match levels {
        2 | 4 | 8 | 16 | 32 => (false, false, (levels as u32).trailing_zeros()),
        3 | 6 | 12 | 24 => (true, false, (levels as u32 / 3).trailing_zeros()),
        _ => (false, true, (levels as u32 / 5).trailing_zeros()),
    };
    assert!(!quints, "the cook writes no quint weights");
    assert_eq!(field(11, 2), 0, "one partition");
    assert_eq!(field(13, 4), 8, "CEM 8, LDR RGB direct");
    let v: Vec<u32> = (0..6).map(|i| field(17 + 8 * i, 8)).collect();
    // The weights: bits from 127 down.
    let wbit = |n: u32| ((bits >> (127 - n)) & 1) as u32;
    let wfield = |at: u32, count: u32| (0..count).fold(0, |acc, i| acc | wbit(at + i) << i);
    let mut q = Vec::new();
    let mut at = 0;
    while q.len() < 16 {
        if !trits {
            q.push((wfield(at, n), 0, false));
            at += n;
            continue;
        }
        // m0 T1:0 m1 T3:2 m2 T4 m3 T6:5 m4 T7
        let widths = [2, 2, 1, 2, 1];
        let mut t = 0;
        let mut shift = 0;
        let mut ms = Vec::new();
        // A group past the last value is cut short: its missing bits read as zeros.
        let count = (16 - q.len()).min(5);
        for &w in &widths[..count] {
            ms.push(wfield(at, n));
            at += n;
            t |= wfield(at, w) << shift;
            at += w;
            shift += w;
        }
        let tr = decode_trits(t);
        for k in 0..count {
            q.push((ms[k], tr[k], true));
        }
    }
    let unquantize = |(m, t, trit): (u32, u32, bool)| -> u32 {
        if !trit {
            // Bit replication to 6 bits.
            let mut value = 0;
            let mut have = 0;
            while have < 6 {
                value = value << n | m;
                have += n;
            }
            let w = value >> (have - 6);
            return if w > 32 { w + 1 } else { w };
        }
        if n == 0 {
            return [0, 32, 64][t as usize];
        }
        let a_bit = m & 1;
        let aa = if a_bit != 0 { 0x7F } else { 0 };
        let (bb, cc) = match n {
            1 => (0, 50),
            2 => {
                let b1 = (m >> 1) & 1;
                (b1 << 6 | b1 << 2 | b1, 23)
            }
            _ => panic!("trit weights of {n} bits"),
        };
        let mut tt = t * cc + bb;
        tt ^= aa;
        tt = (aa & 0x20) | (tt >> 2);
        if tt > 32 {
            tt + 1
        } else {
            tt
        }
    };
    let weights: Vec<u32> = q.into_iter().take(16).map(unquantize).collect();
    let (s0, s1) = (v[0] + v[2] + v[4], v[1] + v[3] + v[5]);
    assert!(s1 >= s0, "no blue contraction");
    std::array::from_fn(|i| {
        let w = weights[i];
        let mix = |e0: u32, e1: u32| {
            let c = ((e0 << 8 | e0) * (64 - w) + (e1 << 8 | e1) * w + 32) >> 6;
            ((c * 255 + 32767) / 65535) as u8
        };
        [mix(v[0], v[1]), mix(v[2], v[3]), mix(v[4], v[5]), 255]
    })
}

/// Two blocks that an independent ASTC decoder decoded (texture_pack_tests.cpp test_block4_astc: a four-colour and a
/// three-colour block at 6 and 3 weight levels): the specification decoder here and the cook's give their colours.
#[test]
fn anchored_blocks_decode_alike() {
    let four: [u8; 16] = [0x43, 0x00, 0xFF, 0x01, 0x00, 0x00, 0x00, 0xFE, 0x01, 0x00, 0x40, 0x39, 0x8D, 0x70, 0xA4, 0x70];
    let three: [u8; 16] = [0x51, 0x00, 0x01, 0xFE, 0x01, 0x00, 0xFE, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x63, 0xE4, 0x1E];
    // Red and blue, mixed at 25 and 39 of 64: each row red, blue, then the mixes.
    let row = [[255, 0, 0, 255], [0, 0, 255, 255], [155, 0, 100, 255], [100, 0, 155, 255]];
    let four_texels = spec_decode(&four);
    assert_eq!(&four_texels[..4], &row);
    assert_eq!(astc_texels(&four), Some(four_texels));
    let three_texels = spec_decode(&three);
    assert_eq!(astc_texels(&three), Some(three_texels));
    assert!(three_texels.iter().all(|t| [[0, 0, 255, 255], [255, 0, 0, 255], [128, 0, 128, 255]].contains(t)));
}

/// Every block the cook writes decodes the same by the specification's rules as by the cook's own decoder, across
/// every weight range it picks.
#[test]
fn astc_blocks_decode_by_the_specification() {
    let mut blocks = Blocks(7);
    let mut ranges = std::collections::HashSet::new();
    for n in 0..20_000 {
        let b = blocks.next(n);
        for source in [Source::Cmpr, Source::Bc1] {
            let astc = to_astc(&b, source);
            ranges.insert(u16::from_le_bytes([astc[0], astc[1]]) & 0x7FF);
            assert_eq!(astc_texels(&astc), Some(spec_decode(&astc)), "block {b:02X?}");
        }
    }
    assert_eq!(ranges.len(), RANGES.len(), "each weight range is picked by some block: {ranges:03X?}");
}

/// The block the run time made at upload before the cook wrote ASTC: the console's endpoints, its mixes at 25 and
/// 39 of 64 (four colours) or 32 (three), as an ASTC GPU shows it.
fn upload_astc(b: &[u8; 8]) -> [[u8; 4]; 16] {
    let c = console(b);
    let weights = if c.four { [0, 64, 25, 39] } else { [0, 64, 32, 32] };
    let to8 = |v16: u32| ((v16 * 255 + 32767) / 65535) as u8;
    std::array::from_fn(|i| {
        let k = ((c.indices >> (2 * i)) & 3) as usize;
        let ch = |n: usize| {
            let (a, z) = (widen(c.codes[n][0], CHANNEL_BITS[n]), widen(c.codes[n][1], CHANNEL_BITS[n]));
            to8(astc_value(a, z, weights[k]))
        };
        [ch(0), ch(1), ch(2), 255]
    })
}

/// The fits come nearer the console's colours than the forms the GPUs got before (the console's blocks sampled as BC1;
/// ASTC made at upload, upload_astc), never farther; a block of two colours or fewer is exact in ASTC.
#[test]
fn fits_come_nearer_the_console() {
    let mut blocks = Blocks(11);
    let (mut bc1_before, mut bc1_after, mut astc_before, mut astc_after) = (0u64, 0u64, 0u64, 0u64);
    let mut astc_most = 0u32;
    for n in 0..20_000 {
        let b = blocks.next(n);
        let console = cmpr_texels(&b);
        let before = most(&bc1_texels(&b), &console);
        let bc1 = to_bc1(&b);
        let after = most(&bc1_texels(&bc1), &console);
        assert!(after <= before, "block {b:02X?}: BC1 {after} past {before}");
        let astc = most(&astc_texels(&to_astc(&b, Source::Cmpr)).unwrap(), &console);
        let uploaded = most(&upload_astc(&b), &console);
        assert!(astc <= uploaded, "block {b:02X?}: ASTC {astc} past {uploaded}");
        astc_before += uploaded as u64;
        let colours = used(u32::from_le_bytes([b[4], b[5], b[6], b[7]])).count_ones();
        let distinct: std::collections::HashSet<[u8; 4]> = console.iter().copied().collect();
        if colours <= 2 || distinct.len() <= 2 {
            assert_eq!(astc, 0, "block {b:02X?}: two colours, ASTC exact");
        }
        if distinct.len() == 1 || (colours <= 2 && (used(u32::from_le_bytes([b[4], b[5], b[6], b[7]])) & 0b1100) == 0) {
            assert_eq!(after, 0, "block {b:02X?}: its endpoints alone, BC1 exact");
        }
        // Two colours: each within the nearest 565 colour's distance (4 of a 255th in red and blue, 2 in green).
        if distinct.len() <= 2 {
            assert!(after <= 4, "block {b:02X?}: two colours, BC1 {after}");
        }
        bc1_before += before as u64;
        bc1_after += after as u64;
        astc_after += astc as u64;
        astc_most = astc_most.max(astc);
    }
    // BC1's thirds cannot make the console's eighths: the refit takes off what the endpoints can (a few hundredths of
    // the error over random blocks, whose endpoints lie far apart; all of it in blocks of their endpoints alone).
    println!(
        "largest error per block summed: BC1 {bc1_before} before, {bc1_after} refit; ASTC {astc_before} before, {astc_after} fitted, {astc_most} at most"
    );
    assert!(bc1_after * 100 < bc1_before * 95, "BC1: {bc1_after} against {bc1_before} before");
    assert!(astc_after * 100 < astc_before * 80, "ASTC: {astc_after} against {astc_before} before");
    assert!(astc_most <= 4, "ASTC within 4 of a 255th of the console's colours, {astc_most} at most");
}

/// A BC1 block keeps its kind: four colours with c0 > c1 (or every texel index 0 when the endpoints met), three with
/// c0 <= c1 and no texel at index 3 (transparent).
#[test]
fn bc1_blocks_keep_their_kind() {
    let mut blocks = Blocks(3);
    for n in 0..20_000 {
        let b = blocks.next(n);
        let four = u16::from_le_bytes([b[0], b[1]]) > u16::from_le_bytes([b[2], b[3]]);
        let out = to_bc1(&b);
        let (c0, c1) = (u16::from_le_bytes([out[0], out[1]]), u16::from_le_bytes([out[2], out[3]]));
        let indices = u32::from_le_bytes([out[4], out[5], out[6], out[7]]);
        if four {
            assert!(c0 > c1 || indices == 0, "block {b:02X?}");
        } else {
            assert!(c0 <= c1 && indices & (indices >> 1) & 0x5555_5555 == 0, "block {b:02X?}");
        }
        assert!(bc1_texels(&out).iter().all(|t| t[3] == 255), "opaque");
    }
}

/// The cook's own BC1 blocks (levels it made) as ASTC: their thirds at the weights 21 and 43 of 64, within 2 of a 255th
/// of what a BC1 GPU shows; a two-colour block exact.
#[test]
fn bc1_blocks_as_astc() {
    let mut blocks = Blocks(5);
    for n in 0..5_000 {
        let b = blocks.next(n);
        let shown = bc1_texels(&b);
        let astc = most(&astc_texels(&to_astc(&b, Source::Bc1)).unwrap(), &shown);
        let distinct: std::collections::HashSet<[u8; 4]> = shown.iter().copied().collect();
        assert!(astc <= 2, "block {b:02X?}: {astc}");
        if distinct.len() <= 2 {
            assert_eq!(astc, 0, "block {b:02X?}: two colours, exact");
        }
    }
}

/// The device's form: ASTC on phones and tablets, BC7 elsewhere (a computer's GPU samples BC7: Direct3D 11's level and
/// later, Vulkan's textureCompressionBC, Apple silicon's Macs).
#[test]
fn the_device_names_the_form() {
    let phone = cfg!(any(target_os = "android", target_os = "ios"));
    assert_eq!(device_form(), if phone { BlockForm::Astc } else { BlockForm::Bc7 });
}

/// However many fits are asked for, as many are held, and each is the key's own.
#[test]
fn the_fits_held_are_bounded_and_right() {
    let mut fits = Fits::<(u32, u32), u64>::new();
    let of = |k: (u32, u32)| u64::from(k.0) << 32 | u64::from(k.1 ^ 0x5A5A);
    let mut made = 0;
    let keys = Fits::<(u32, u32), u64>::PLACES as u32 * 6;
    for n in (0..keys).chain(0..keys).chain((0..keys).flat_map(|n| [n, n])) {
        let key = (n / 7, n);
        let value = fits.of(key, || {
            made += 1;
            of(key)
        });
        assert_eq!(value, of(key));
    }
    assert_eq!(fits.places.len(), Fits::<(u32, u32), u64>::PLACES);
    assert!(made < keys * 3, "{made} of {} made: none was held", keys * 4);
}
