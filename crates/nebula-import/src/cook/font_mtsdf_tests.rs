use super::*;

/// A contour of lines through points (y down).
fn lines(points: &[(f64, f64)]) -> Vec<Edge> {
    (0..points.len())
        .map(|i| {
            let (a, b) = (points[i], points[(i + 1) % points.len()]);
            Edge::line(P::new(a.0, a.1), P::new(b.0, b.1))
        })
        .collect()
}

/// A circle of four cubic curves, the other way round with a negative radius.
fn circle(x: f64, y: f64, r: f64) -> Vec<Edge> {
    const K: f64 = 0.552_284_75;
    let a = r.abs();
    let at = |u: f64, v: f64| P::new(x + r * u, y + a * v);
    let quarter = |u: f64, v: f64, s: f64, t: f64| Edge::cubic(at(u, v), at(u + K * s, v + K * t), at(s + K * u, t + K * v), at(s, t));
    vec![quarter(1.0, 0.0, 0.0, 1.0), quarter(0.0, 1.0, -1.0, 0.0), quarter(-1.0, 0.0, 0.0, -1.0), quarter(0.0, -1.0, 1.0, 0.0)]
}

/// The shapes the checks run over: what letters are made of.
fn shapes() -> Vec<(&'static str, Vec<Vec<Edge>>)> {
    let star: Vec<(f64, f64)> = (0..10)
        .map(|i| {
            let (turn, r) = (f64::from(i) * std::f64::consts::PI / 5.0, if i % 2 == 0 { 20.0 } else { 9.0 });
            (22.0 + r * turn.sin(), -18.0 - r * turn.cos())
        })
        .collect();
    let a = P::new(8.0, 0.0);
    let leaf = vec![Edge::quad(a, P::new(2.0, -30.0), P::new(30.0, -34.0)), Edge::quad(P::new(30.0, -34.0), P::new(34.0, -6.0), a)];
    vec![
        ("a square", vec![lines(&[(4.0, -32.0), (32.0, -32.0), (32.0, -4.0), (4.0, -4.0)])]),
        ("a triangle on its point", vec![lines(&[(2.4, -33.6), (26.4, -33.6), (14.4, 0.0)])]),
        ("a star", vec![lines(&star)]),
        ("a drop with one corner", vec![vec![Edge::quad(P::new(16.0, -36.0), P::new(44.0, 0.0), P::new(16.0, 0.0)), Edge::quad(P::new(16.0, 0.0), P::new(-12.0, 0.0), P::new(16.0, -36.0))]]),
        ("a leaf", vec![leaf]),
        ("a ring", vec![circle(20.0, -20.0, 18.0), circle(20.0, -20.0, -11.0)]),
        ("an E with thin strokes", vec![lines(&[(5.0, -34.0), (27.0, -34.0), (27.0, -31.5), (8.0, -31.5), (8.0, -18.5), (24.0, -18.5), (24.0, -16.0), (8.0, -16.0), (8.0, -2.5), (27.0, -2.5), (27.0, 0.0), (5.0, 0.0)])]),
        ("two strokes over each other", vec![lines(&[(2.0, -22.0), (38.0, -22.0), (38.0, -17.0), (2.0, -17.0)]), lines(&[(17.0, -38.0), (22.0, -38.0), (22.0, -2.0), (17.0, -2.0)])]),
        ("a stroke through a ring", vec![circle(20.0, -20.0, 15.0), circle(20.0, -20.0, -10.0), lines(&[(0.0, -22.0), (40.0, -22.0), (40.0, -18.0), (0.0, -18.0)])]),
        ("a circle inside another", vec![circle(20.0, -20.0, 16.0), circle(22.0, -18.0, 6.0)]),
    ]
}

/// The share of a pixel `side` texels wide, from (x, y) on, that the shape covers: 64 samples.
fn covered(shape: &Shape, x: f64, y: f64, side: f64) -> f64 {
    (0..8).map(|j| covered_row(&shape.spans(y + (f64::from(j) + 0.5) * side / 8.0), x, side)).sum::<f64>() / 8.0
}

fn covered_row(spans: &[(f64, f64)], x: f64, side: f64) -> f64 {
    (0..8)
        .filter(|i| {
            let at = x + (f64::from(*i) + 0.5) * side / 8.0;
            spans.iter().any(|s| at >= s.0 && at < s.1)
        })
        .count() as f64
        / 8.0
}

/// How a glyph is drawn from its field at `size` pixels an em, against its outline with 64 samples a pixel: the mean error of
/// the pixels of its quad, and the largest. `channels` picks what the fill is read from.
pub(crate) fn drawn_error(shape: &Shape, field: &Field, size: f64, channels: fn([f64; 4]) -> f64) -> (f64, f64) {
    let side = f64::from(EM) / size;
    let (first_x, first_y) = ((field.left / side).floor(), (field.top / side).floor());
    let (across, down) = ((field.width as f64 / side).ceil() as usize + 1, (field.height as f64 / side).ceil() as usize + 1);
    let (mut sum, mut most) = (0.0, 0.0f64);
    for j in 0..down {
        for i in 0..across {
            let (x, y) = ((first_x + i as f64) * side, (first_y + j as f64) * side);
            let read = channels(field.read(P::new(x + 0.5 * side, y + 0.5 * side)));
            let drawn = ((read - 0.5) * f64::from(RANGE) / side + 0.5).clamp(0.0, 1.0);
            let error = (drawn - covered(shape, x, y, side)).abs();
            sum += error;
            most = most.max(error);
        }
    }
    (sum / (across * down) as f64, most)
}

fn by_median(t: [f64; 4]) -> f64 {
    median([t[0], t[1], t[2]])
}

/// The sizes of audit 06 section 8.3: a small text, a settings row and a title at 2160 lines.
const SIZES: [f64; 3] = [24.0, 71.0, 104.0];

#[test]
fn each_shape_is_drawn_as_its_outline_at_every_size() {
    let mut by_alpha = 0;
    for (name, contours) in shapes() {
        let shape = Shape::filled(contours);
        let field = Field::of(shape.clone());
        for size in SIZES {
            let (mean, most) = drawn_error(&shape, &field, size, by_median);
            println!("{name} at {size}: mean {:.3} %, largest {:.1} %", mean * 100.0, most * 100.0);
            assert!(mean <= 0.01, "{name} at {size}: {:.3} % of its pixels' coverage is wrong", mean * 100.0);
            // One distance alone rounds the corners: the test must be able to tell.
            let (alone, _) = drawn_error(&shape, &field, size, |t| t[0]);
            by_alpha += usize::from(alone > 0.01);
        }
    }
    assert!(by_alpha >= 12, "red alone passes as the median in all but {by_alpha} of the sizes and shapes");
}

#[test]
fn corners_stay_sharp() {
    let shape = Shape::filled(vec![lines(&[(4.0, -32.0), (32.0, -32.0), (32.0, -4.0), (4.0, -4.0)])]);
    let field = Field::of(shape);
    // 0.35 texels inside the corner along its middle line: inked by the median, and not by the one distance.
    let q = P::new(4.25, -31.75);
    let read = field.read(q);
    assert!(by_median(read) > 0.5, "{read:?}");
    let out = P::new(3.8, -32.2);
    assert!(by_median(field.read(out)) < 0.5, "{:?}", field.read(out));
    assert!(read[3] < by_median(read), "the true distance is rounder: {read:?}");
}

#[test]
fn alpha_is_the_true_distance_all_round() {
    for (name, contours) in shapes() {
        let shape = Shape::filled(contours);
        let field = Field::of(shape.clone());
        for y in 0..field.height {
            for x in 0..field.width {
                let distance = shape.distance(field.place(x as f64, y as f64)).clamp(-3.0, 3.0);
                let stored = (f64::from(field.texels[y * field.width + x][3]) / 255.0 - 0.5) * f64::from(RANGE);
                assert!((stored - distance).abs() <= 0.013, "{name} at {x}, {y}: {stored} for {distance}");
            }
        }
        // The spread is there on all four sides: the outermost texels hold nothing of the ink.
        let b = shape.bounds();
        assert!(field.left <= b[0] - 3.0 + 1e-3 && field.top <= b[1] - 3.0 + 1e-3, "{name}");
        assert!(field.left + field.width as f64 >= b[2] + 3.0 - 1e-3 && field.top + field.height as f64 >= b[3] + 3.0 - 1e-3, "{name}");
        let edge = |x: usize, y: usize| {
            let t = field.texels[y * field.width + x].map(f64::from);
            // The median beside a sharp tip runs on with the tip's sides, outside the ink all the same.
            by_median(t) < 127.0 && t[3] <= 22.0
        };
        assert!((0..field.width).all(|x| edge(x, 0) && edge(x, field.height - 1)), "{name}: ink at the top or bottom edge");
        assert!((0..field.height).all(|y| edge(0, y) && edge(field.width - 1, y)), "{name}: ink at the left or right edge");
    }
}

#[test]
fn nothing_is_drawn_between_the_texels_that_is_not_there() {
    for (name, contours) in shapes() {
        let shape = Shape::filled(contours);
        let field = Field::of(shape.clone());
        // Eight places between two texels, where settle looks at four.
        for j in 0..(field.height - 1) * 8 {
            let y = (j as f64 + 0.3) / 8.0;
            let spans = shape.spans(field.top + 0.5 + y);
            for i in 0..(field.width - 1) * 8 {
                let q = field.place((i as f64 + 0.3) / 8.0, y);
                let drawn = by_median(field.read(q)) >= 0.5;
                let inked = spans.iter().any(|s| q.x >= s.0 && q.x < s.1);
                assert!(drawn == inked || shape.distance(q).abs() <= WRONG + 0.15, "{name}: drawn {drawn} at {q:?}, {} from the outline", shape.distance(q));
            }
        }
    }
}

#[test]
fn contours_over_each_other_are_one_outline() {
    let of = |name: &str| Shape::filled(shapes().into_iter().find(|s| s.0 == name).unwrap().1);
    let cross = of("two strokes over each other");
    assert_eq!(cross.contours.iter().map(Vec::len).collect::<Vec<_>>(), [12], "a plus has twelve sides");
    // Where the strokes cross, the outline is as far as the plus's own corners are.
    assert!((cross.distance(P::new(19.5, -19.5)) - 12.5f64.sqrt()).abs() < 1e-6, "{}", cross.distance(P::new(19.5, -19.5)));
    assert_eq!(of("a circle inside another").contours.len(), 1);
    // The stroke through the ring leaves the outside and the ring's two halves.
    assert_eq!(of("a stroke through a ring").contours.len(), 3);
    // Contours the other way round are the same shape.
    for (name, contours) in shapes() {
        let turned = contours.iter().map(|c| c.iter().rev().map(Edge::reversed).collect()).collect();
        let (a, b) = (Field::of(Shape::filled(contours)), Field::of(Shape::filled(turned)));
        assert_eq!((a.width, a.height), (b.width, b.height), "{name}");
        let apart = a.texels.iter().zip(&b.texels).map(|(a, b)| a[3].abs_diff(b[3])).max();
        assert!(apart <= Some(1), "{name}: {apart:?}");
    }
}

#[test]
fn a_part_of_a_curve_is_the_curve() {
    let curves = [
        Edge::line(P::new(1.0, 2.0), P::new(9.0, -3.0)),
        Edge::quad(P::new(1.0, 2.0), P::new(5.0, 9.0), P::new(9.0, -3.0)),
        Edge::cubic(P::new(1.0, 2.0), P::new(3.0, 9.0), P::new(12.0, 6.0), P::new(9.0, -3.0)),
    ];
    for curve in curves {
        let part = curve.part(0.25, 0.75);
        for i in 0..=10 {
            let t = f64::from(i) / 10.0;
            assert!((part.at(t) - curve.at(0.25 + 0.5 * t)).length() < 1e-9, "{curve:?} at {t}");
            assert!((curve.reversed().at(t) - curve.at(1.0 - t)).length() < 1e-9, "{curve:?} turned at {t}");
        }
        // The nearest place, against the curve walked in small steps.
        let mut places = Vec::new();
        for q in [P::new(0.0, 0.0), P::new(6.0, 3.0), P::new(12.0, 8.0), P::new(5.0, 5.5), P::new(9.5, -4.0)] {
            let walked = (0..=4000).map(|i| (curve.at(f64::from(i) / 4000.0) - q).length()).fold(f64::INFINITY, f64::min);
            assert!((curve.near(q, &mut places).distance.abs() - walked).abs() < 2e-3, "{curve:?} from {q:?}");
        }
    }
    // Roots of three kinds: three, one, and a square's.
    let of = |a, b, c, d| {
        let mut out = Vec::new();
        roots(a, b, c, d, &mut out);
        out.sort_by(f64::total_cmp);
        out
    };
    let close = |found: Vec<f64>, wanted: &[f64]| found.len() == wanted.len() && found.iter().zip(wanted).all(|(a, b)| (a - b).abs() < 1e-6);
    assert!(close(of(1.0, -6.0, 11.0, -6.0), &[1.0, 2.0, 3.0]), "{:?}", of(1.0, -6.0, 11.0, -6.0));
    assert!(close(of(1.0, 0.0, 0.0, -8.0), &[2.0]), "{:?}", of(1.0, 0.0, 0.0, -8.0));
    assert!(close(of(0.0, 2.0, -6.0, 4.0), &[1.0, 2.0]), "{:?}", of(0.0, 2.0, -6.0, 4.0));
}
