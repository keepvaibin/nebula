//! The stages' light probes (cook/probe_bake.rs): what they hold is the light that is there, no face is given less than
//! none, no light comes through a wall, one ground and light give one file, and a damaged file is refused.
//! The golden file is what the renderer's reader is held to (runtime/src/render/pbr/enhanced_pbr_tests.cpp).

use nebula_import::cook::pbr_pack::probe_bake::*;
use nebula_import::cook::pbr_pack::sum;
use std::f32::consts::PI;

const STILL: [[f32; 4]; 3] = [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0]];

fn dot(a: F3, b: F3) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
fn close(a: f32, b: f32, part: f32) -> bool {
    (a - b).abs() <= part * b.abs().max(1e-3)
}

/// A box's six walls of two faces each, seen from outside or, turned, from inside.
fn walls(low: F3, high: F3, inside: bool, matter: Matter) -> Solid {
    let mut out = Solid { matter: vec![matter], ..Solid::default() };
    let c = |n: usize| [0, 1, 2].map(|k: usize| if n >> k & 1 == 1 { high[k] } else { low[k] });
    for q in [[0, 4, 6, 2], [1, 3, 7, 5], [0, 1, 5, 4], [2, 6, 7, 3], [0, 2, 3, 1], [4, 5, 7, 6]] {
        for t in [[q[0], q[1], q[2]], [q[0], q[2], q[3]]] {
            let t = if inside { [t[0], t[2], t[1]] } else { t };
            out.faces.push(t.map(c));
            out.of.push(0);
        }
    }
    out
}
fn grey(albedo: f32) -> Matter {
    Matter { albedo: [albedo; 3], ..Matter::default() }
}
fn ground(parts: &[Solid]) -> Ground {
    let mut out = Ground::default();
    parts.iter().for_each(|p| out.place(p, &STILL));
    out.close();
    out
}
/// A sky of one light everywhere.
fn even(light: F3) -> Outside {
    Outside { sky: vec![light; 6 * 16 * 16], turn: [[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]], lamps: Vec::new(), room: false }
}

#[test]
fn the_harmonics_hold_a_faces_light() {
    // Light that is 1 + d.a: a face along n takes 1 + 2/3 n.a of it over pi. The second order: 3/2 (d.a)^2 - 1/2 gives 1/4.
    let a = [0.6, -0.48, 0.64];
    let rays = spiral(20000);
    let light = Light::of(rays.iter().map(|&d| (d, [1.0 + dot(d, a), 1.0 + (1.5 * dot(d, a).powi(2) - 0.5), 3.0], 1.0 / 20000.0)));
    for n in spiral(50) {
        let [first, second, even] = light.at(n);
        assert!(close(first, 1.0 + 2.0 / 3.0 * dot(n, a), 2e-3), "{first}");
        assert!(close(second, 1.0 + 0.25 * (1.5 * dot(n, a).powi(2) - 0.5), 2e-3), "{second}");
        assert!(close(even, 3.0, 1e-3), "{even}");
    }
}

#[test]
fn no_face_is_given_less_than_no_light() {
    // One narrow light: its harmonics as they are go far below nothing on the other side.
    let held = Held::default();
    for toward in spiral(64) {
        let light = Light::of([(toward, [50.0, 8.0, 0.5], 0.01)].into_iter());
        let least = |l: &Light| spiral(700).into_iter().flat_map(|n| l.at(n)).fold(f32::MAX, f32::min);
        assert!(least(&light) < -0.05, "the light needs holding: {}", least(&light));
        let kept = Record::pack(&light, 0.0, 1.0, &held).open();
        assert!(least(&kept) >= -1e-4, "{toward:?}: {}", least(&kept));
        assert!(kept.at(toward)[0] > 1.8 * kept.mean[0], "its own side stays the bright one");
        assert!((0..3).all(|c| (kept.mean[c] - light.mean[c]).abs() < light.mean[0] / 500.0), "the mean is as it was");
    }
}

#[test]
fn under_an_even_sky_every_open_face_is_lit_evenly() {
    let outside = even([2.0, 4.0, 8.0]);
    let slab = ground(&[walls([-1500.0, -400.0, -1500.0], [1500.0, 0.0, 1500.0], false, grey(0.0))]);
    let probes = bake("SlabGalaxy", &slab, &outside, DESKTOP).unwrap();
    assert_eq!(probes.levels[0].spacing, SPACING_LEAST);
    assert_eq!(probes.levels[1].spacing, SPACING_LEAST * WIDER);
    // Its top sees the whole half-sphere of the sky, and nothing else lights it.
    for at in [[0.0, 0.0, 0.0], [850.0, 0.0, -1230.0], [-1100.0, 0.0, 333.0]] {
        let found = probes.light(at, [0.0, 1.0, 0.0], [0.0, 1.0, 0.0]);
        assert!(found.held > 0.999, "{found:?}");
        assert!((0..3).all(|c| close(found.light[c], outside.sky[0][c], 0.06)), "{found:?}");
    }
    // Far from any ground there is the whole sky.
    let high = probes.light([0.0, 9e4, 0.0], [1.0, 0.0, 0.0], [1.0, 0.0, 0.0]);
    assert!(high.held == 0.0 && close(high.light[1], 4.0, 0.01), "{high:?}");
}

#[test]
fn a_white_room_keeps_its_light_and_a_grey_one_loses_it_by_the_rule() {
    // A closed room whose walls all glow alike and throw on `a`: 1 + a + a^2 + a^3 of it everywhere (three times over).
    for a in [0.0f32, 0.5, 0.8] {
        let matter = Matter { albedo: [a; 3], emission: [100.0, 50.0, 25.0], sheet: false };
        let room = ground(&[walls([-600.0; 3], [600.0; 3], true, matter)]);
        let probes = bake("RoomGalaxy", &room, &Outside { room: true, ..even([0.0; 3]) }, DESKTOP).unwrap();
        let whole = 1.0 + a + a * a + a * a * a;
        for (at, n) in [([-600.0, 0.0, 0.0], [1.0, 0.0, 0.0]), ([0.0, -600.0, 300.0], [0.0, 1.0, 0.0]), ([0.0; 3], [0.0, 0.0, 1.0])] {
            let found = probes.light(at, n, n);
            assert!(close(found.light[0], 100.0 * whole, 0.05), "albedo {a}: {} of {}", found.light[0], 100.0 * whole);
            assert!(found.bodies == 0.0);
        }
        assert!(close(probes.open.open().mean[1], 50.0 * whole, 0.05), "where no probe stands is the room's own mean");
    }
}

#[test]
fn no_light_comes_through_a_wall() {
    // A dark room in a bright open: its walls are two fifths of a spacing thick and nothing glows in it.
    let shut = [walls([-600.0; 3], [600.0; 3], true, grey(0.5)), walls([-640.0; 3], [640.0; 3], false, grey(0.5))];
    let probes = bake("CaveGalaxy", &ground(&shut), &even([100.0; 3]), DESKTOP).unwrap();
    let out = probes.light([640.0, 0.0, 0.0], [1.0, 0.0, 0.0], [1.0, 0.0, 0.0]);
    assert!(close(out.light[0], 100.0, 0.08), "{out:?}");
    // In the air of it too, where the close lattice has no bricks.
    let air = probes.light([30.0, -40.0, 20.0], [0.0, 1.0, 0.0], [0.0, 1.0, 0.0]);
    assert!(air.held > 0.999 && air.light[0] < 1.0, "{air:?}");
    let mut most = 0.0f32;
    for y in -5..=5 {
        for z in -5..=5 {
            let at = [600.0, y as f32 * 100.0 + 13.0, z as f32 * 100.0 + 31.0];
            most = most.max(probes.light(at, [-1.0, 0.0, 0.0], [-1.0, 0.0, 0.0]).light[0]);
        }
    }
    assert!(most < 1.0, "{most} cd/m2 of the hundred outside comes in");
    // Planted: probes that do not know how far they see let it in.
    let blind = Probes { depths: vec![[[255, 0]; 64]; probes.depths.len()], records: probes.records.iter().map(|r| Record([r.0[0], r.0[1], r.0[2], r.0[3], r.0[4], r.0[5], r.0[6], r.0[7] | 0xFF00])).collect(), ..probes };
    let through = blind.light([600.0, 13.0, 31.0], [-1.0, 0.0, 0.0], [-1.0, 0.0, 0.0]);
    assert!(through.light[0] > 1.0, "the test sees a leak: {through:?}");
}

#[test]
fn the_sun_is_in_what_the_ground_throws_on_and_nowhere_else() {
    let sun = Lamp { toward: [0.0, 1.0, 0.0], radius: 0.0093, light: [100.0, 90.0, 80.0], sharp: true };
    let outside = Outside { sky: Vec::new(), lamps: vec![sun], ..even([0.0; 3]) };
    let slab = ground(&[walls([-2500.0, -400.0, -2500.0], [2500.0, 0.0, 2500.0], false, grey(0.5))]);
    let probes = bake("SunGalaxy", &slab, &outside, DESKTOP).unwrap();
    let up = probes.light([0.0; 3], [0.0, 1.0, 0.0], [0.0, 1.0, 0.0]);
    assert!(up.light[0] < 3.0, "the floor itself sees a dark sky: {up:?}");
    // A face over the floor that looks down takes what the floor throws on: half of the sun's hundred.
    let down = probes.light([0.0, 60.0, 0.0], [0.0, -1.0, 0.0], [0.0, -1.0, 0.0]);
    assert!(close(down.light[0], 50.0, 0.12) && close(down.light[2] / down.light[0], 0.8, 0.02), "{down:?}");
    assert!(down.bodies > 0.98, "all of it is the sun's: {down:?}");
    assert_eq!(probes.open.open().mean, [0.0; 3], "the sun is not in the open sky");
}

#[test]
fn a_wide_body_lights_the_ground_by_its_lux() {
    // Half the sky aglow straight up, and a window of ten degrees: E over pi on a face square to each is what is given.
    for radius in [80.0f32, 40.0, 10.0] {
        let body = Lamp { toward: [0.0, 1.0, 0.0], radius: radius.to_radians(), light: [40.0; 3], sharp: false };
        let outside = Outside { sky: Vec::new(), lamps: vec![body], ..even([0.0; 3]) };
        let slab = ground(&[walls([-1500.0, -400.0, -1500.0], [1500.0, 0.0, 1500.0], false, grey(0.0))]);
        let probes = bake("LavaGalaxy", &slab, &outside, MOBILE).unwrap();
        let up = probes.light([50.0, 0.0, 50.0], [0.0, 1.0, 0.0], [0.0, 1.0, 0.0]);
        // A narrow light's harmonics are drawn in and cut at the second order: never more than is there by a twentieth.
        assert!(up.light[0] < 40.0 * 1.1 && up.light[0] > 40.0 * 0.6, "{radius} degrees: {up:?}");
        assert!(up.bodies > 0.98);
        let under = probes.light([0.0, -400.0, 0.0], [0.0, -1.0, 0.0], [0.0, -1.0, 0.0]);
        assert!(under.light[0] < 1.0, "the slab's shadow: {under:?}");
    }
}

#[test]
fn the_probes_go_in_their_bytes_and_are_the_same_each_time() {
    let wide = walls([-40000.0, -500.0, -40000.0], [40000.0, 0.0, 40000.0], false, grey(0.4));
    let tower = walls([2000.0, 0.0, 2000.0], [3000.0, 9000.0, 3000.0], false, Matter { emission: [30.0, 1.0, 0.0], ..grey(0.7) });
    let place = ground(&[wide, tower]);
    let sun = Lamp { toward: [0.6, 0.8, 0.0], radius: 0.01, light: [100.0; 3], sharp: true };
    let outside = Outside { lamps: vec![sun], ..even([1.0, 2.0, 3.0]) };
    let mut spacing = 0.0;
    for most in [2 << 20, 1 << 20, 300 << 10] {
        let probes = bake("WideGalaxy", &place, &outside, most).unwrap();
        let bytes = probes.to_bytes();
        assert!(bytes.len() <= most && bytes.len() > most / 2, "{} bytes of {most}", bytes.len());
        assert!(probes.levels[0].spacing > spacing, "fewer bytes, fewer probes");
        spacing = probes.levels[0].spacing;
        assert_eq!(bytes, bake("WideGalaxy", &place, &outside, most).unwrap().to_bytes());
        assert_eq!(Probes::read(&bytes).unwrap(), probes);
    }
    assert!(bake("Nowhere", &ground(&[]), &outside, DESKTOP).is_none());
}

/// A room with a lamp for a wall and a window: every part of the format has something in it, and it is small.
fn small() -> Probes {
    let red = Matter { emission: [200.0, 20.0, 2.0], ..grey(0.5) };
    let parts = [walls([-250.0, -150.0, -250.0], [250.0, 150.0, 250.0], false, grey(0.6)), walls([-900.0, -150.0, -80.0], [-700.0, 100.0, 80.0], false, red)];
    let lamps = vec![
        Lamp { toward: [0.6, 0.8, 0.0], radius: 0.01, light: [100.0, 95.0, 90.0], sharp: true },
        Lamp { toward: [0.0, -1.0, 0.0], radius: 60.0 * PI / 180.0, light: [1.0, 2.0, 9.0], sharp: false },
    ];
    bake("OrbitGalaxy", &ground(&parts), &Outside { lamps, ..even([2.0, 3.0, 6.0]) }, 170 << 10).unwrap()
}

const GOLDEN: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../../runtime/src/render/pbr/probes_golden.npro");
const FOUND: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../../runtime/src/render/pbr/probes_golden.txt");

/// What the file gives at two hundred points of every kind (on its ground, beside it, far off): the place, the bearing, the
/// view, then the light, the bodies' share and how much is the probes', each as the number's own bits.
fn found(probes: &Probes) -> String {
    let directions = spiral(200);
    let mut out = String::from("# What probe_bake.rs finds in probes_golden.npro at points of it, and irradiance_probes.hlsli must: place, bearing, view, light,\n# the bodies' share and the probes' share, as the bits of each.\n");
    for (n, &d) in directions.iter().enumerate() {
        let (at, normal) = (d.map(|v| v * (100.0 + 9.0 * n as f32)), directions[(n * 37) % 200]);
        let view = directions[(n * 73 + 5) % 200];
        let f = probes.light(at, normal, view);
        let all = at.iter().chain(&normal).chain(&view).chain(&f.light).chain([&f.bodies, &f.held]);
        out += &all.map(|v| format!("{:08x}", v.to_bits())).collect::<Vec<_>>().join(" ");
        out += "\n";
    }
    out
}

#[test]
fn the_golden_file_is_read_as_it_was_written() {
    let bytes = std::fs::read(GOLDEN).unwrap();
    let probes = Probes::read(&bytes).unwrap();
    assert_eq!(probes.to_bytes(), bytes, "read and written again");
    assert_eq!(found(&probes), std::fs::read_to_string(FOUND).unwrap().replace('\r', ""));
    let now = small();
    assert_eq!(now.levels, probes.levels);
    // The bake's own numbers may round another way on another machine: its light may not.
    for n in spiral(40) {
        let (a, b) = (now.light(n.map(|v| v * 400.0), n, n), probes.light(n.map(|v| v * 400.0), n, n));
        assert!((0..3).all(|c| close(a.light[c], b.light[c], 0.02)), "{a:?} and {b:?}");
    }
}

/// Writes the golden files anew after the format or the bake is changed on purpose.
#[test]
#[ignore = "writes probes_golden.npro and probes_golden.txt"]
fn write_the_golden_probes() {
    let probes = small();
    std::fs::write(GOLDEN, probes.to_bytes()).unwrap();
    std::fs::write(FOUND, found(&probes)).unwrap();
}

#[test]
fn a_damaged_file_is_refused() {
    let whole = std::fs::read(GOLDEN).unwrap();
    for n in (0..whole.len()).step_by(997).chain([0, 4, HEAD - 1, HEAD, whole.len() - 16, whole.len() - 1]) {
        assert!(Probes::read(&whole[..n]).is_err(), "cut at {n}");
    }
    for n in (0..whole.len()).step_by(1009) {
        let mut bad = whole.clone();
        bad[n] ^= 4;
        assert!(Probes::read(&bad).is_err(), "a bit of byte {n}");
    }
    // Faults that bring their own right sum.
    let after = |plant: &dyn Fn(&mut Vec<u8>)| -> String {
        let mut bytes = whole.clone();
        plant(&mut bytes);
        let right = sum(&bytes[32..]).to_le_bytes();
        bytes[24..32].copy_from_slice(&right);
        Probes::read(&bytes).map(|_| ()).expect_err("a planted fault is refused").to_string()
    };
    let put = |at: usize, v: u32| move |b: &mut Vec<u8>| b[at..at + 4].copy_from_slice(&v.to_le_bytes());
    assert!(after(&put(0, 0)).contains("not a stage's"));
    assert!(after(&put(4, 2)).contains("version 2"));
    assert!(after(&put(8, 144)).contains("another shape"));
    assert!(after(&|b| b.extend([0; 16])).contains("bytes long"));
    assert!(after(&put(32, f32::NAN.to_bits())).contains("starts nowhere"));
    assert!(after(&put(44, 0)).contains("no size"));
    assert!(after(&put(76, f32::INFINITY.to_bits())).contains("no size"));
    assert!(after(&put(48, 0)).contains("lattice of"));
    assert!(after(&put(60, 1)).contains("bricks of"));
    assert!(after(&put(96, 0)).contains("no stage"));
    assert!(after(&put(HEAD, 0x0001_0002)).contains("out of its order"));
    let cells = [48, 80].map(|at| (0..3).map(|k| whole[at + 4 * k] as usize).product::<usize>()).iter().sum::<usize>();
    let records = (HEAD + cells * 2).next_multiple_of(16);
    assert!(after(&put(records + 28, 0x0001_FF00)).contains("spare byte"));
    // Harmonics that take more than the mean away on one side.
    assert!(after(&put(records + 4, 0x7F7F_7F7F)).contains("less than no light"));
    assert!(after(&put(HEAD - 28, 0x7F7F_7F7F)).contains("less than no light"), "the open's record too");
}

/// PBR_DISC, PBR_OUT (a folder): every stage's probes for a computer and for a phone (npro/<stage>.npro, .mobile.npro), and a
/// table of them (probes.tsv).
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn every_stage_is_baked() {
    use nebula_import::cook::{census_invariants, pbr_pack};
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap()).join("npro");
    std::fs::create_dir_all(&out).unwrap();
    let tables = census_invariants::shipped().unwrap();
    let disc = std::env::var("PBR_DISC").unwrap();
    let mut text = String::from("stage\tkind\tspacing\tbricks\tprobes\tfree\tbytes\topen\tseconds\n");
    for (kind, most) in [("", DESKTOP), (".mobile", MOBILE)] {
        let gathered = pbr_pack::gather(disc.as_ref(), &tables).unwrap();
        let mut last = std::time::Instant::now();
        let mut count = 0;
        let mut take = |p: Probes| -> anyhow::Result<()> {
            let bytes = p.to_bytes();
            assert!(bytes.len() <= most, "{}: {} bytes", p.stage, bytes.len());
            assert_eq!(Probes::read(&bytes)?, p);
            let free = p.records.iter().filter(|r| r.worth() == 1.0).count();
            let open = p.open.open().mean;
            text += &format!("{}\t{kind}\t{:.0}\t{:?}\t{}\t{:.3}\t{}\t{open:.2?}\t{:.2}\n", p.stage, p.levels[0].spacing, p.levels[0].bricks, p.records.len(), free as f32 / p.records.len() as f32, bytes.len(), last.elapsed().as_secs_f32());
            std::fs::write(out.join(format!("{}{kind}.npro", p.stage)), bytes)?;
            last = std::time::Instant::now();
            count += 1;
            Ok(())
        };
        gathered.cook_lit(&tables, 256, &mut |_| Ok(()), Some((most, &mut take))).unwrap();
        println!("{count} stages{kind}");
    }
    std::fs::write(out.join("probes.tsv"), text).unwrap();
}
