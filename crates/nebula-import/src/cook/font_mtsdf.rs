//! Distance fields with three channels made from a glyph's outline (audit 06 section 8.3, audit 01 section 8.6 UF1): red,
//! green and blue each hold the distance to part of the outline, so that their median keeps a corner sharp at any size, and
//! alpha holds the distance to the whole outline, for outlines, glows and shadows. The method is the one msdfgen published
//! (Viktor Chlumsky, "Shape Decomposition for Multi-channel Distance Fields", 2015); this is the cook's own writing of it.
//!
//! 1. `Shape::of` takes the outline's lines and curves and makes them the boundary of what the font fills (the nonzero
//!    rule): where contours cross or lie over each other, the parts inside the ink go.
//! 2. `colour` gives each edge two of the three channels, so that the two edges of a corner share one.
//! 3. `Field::of` writes, for each texel, each channel's distance to its nearest edge and alpha's to the nearest of all.
//! 4. `Field::settle` looks between the texels: where the median would draw ink that is not there, or leave out ink that
//!    is, the texels around it take the true distance.

use ttf_parser::{Face, GlyphId, OutlineBuilder};

/// A field's texels an em, and how many texels its values span: from RANGE / 2 outside the outline to as many inside.
pub const EM: u32 = 48;
pub const RANGE: u32 = 6;
/// Texels kept around the ink on all four sides: where the field ends.
pub const SPREAD: u32 = RANGE / 2;

/// The sine of the least turn that is a corner (8 degrees).
const CORNER: f64 = 0.14;
/// The most a median may be wrong by, in texels, before its texels take the true distance.
const WRONG: f64 = 0.25;
/// Points looked at between two texels each way.
const BETWEEN: usize = 4;
/// Two points this near (texels) are one.
const SAME: f64 = 1.0e-4;

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct P {
    pub x: f64,
    pub y: f64,
}

impl P {
    pub fn new(x: f64, y: f64) -> P {
        P { x, y }
    }
    fn dot(self, o: P) -> f64 {
        self.x * o.x + self.y * o.y
    }
    fn cross(self, o: P) -> f64 {
        self.x * o.y - self.y * o.x
    }
    fn length(self) -> f64 {
        self.dot(self).sqrt()
    }
    fn unit(self) -> P {
        let l = self.length();
        if l == 0.0 {
            P::default()
        } else {
            self * (1.0 / l)
        }
    }
    fn mix(self, o: P, t: f64) -> P {
        self + (o - self) * t
    }
}
impl std::ops::Add for P {
    type Output = P;
    fn add(self, o: P) -> P {
        P::new(self.x + o.x, self.y + o.y)
    }
}
impl std::ops::Sub for P {
    type Output = P;
    fn sub(self, o: P) -> P {
        P::new(self.x - o.x, self.y - o.y)
    }
}
impl std::ops::Mul<f64> for P {
    type Output = P;
    fn mul(self, k: f64) -> P {
        P::new(self.x * k, self.y * k)
    }
}

/// A line, a quadratic or a cubic curve (degree 1, 2, 3).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Edge {
    p: [P; 4],
    degree: usize,
    /// The channels it is in: 1 red, 2 green, 4 blue.
    channels: u8,
}

/// How far a point is from an edge: `distance` signed (positive where the edge's way cross the way to the point is),
/// `aslant` how far the point stands from straight across its nearest place (0: straight across), that place's `t`, below 0
/// or above 1 past an end.
#[derive(Clone, Copy, Debug)]
struct Near {
    distance: f64,
    aslant: f64,
    t: f64,
}

impl Near {
    const FAR: Near = Near { distance: f64::INFINITY, aslant: 1.0, t: 0.0 };
    fn nearer(&self, o: &Near) -> bool {
        let (a, b) = (self.distance.abs(), o.distance.abs());
        // At a corner both edges are as near: the one the point stands straighter across from has the right side.
        if (a - b).abs() <= 1.0e-9 * (1.0 + a.min(b)) {
            self.aslant < o.aslant
        } else {
            a < b
        }
    }
}

impl Edge {
    pub fn line(a: P, b: P) -> Edge {
        Edge { p: [a, b, b, b], degree: 1, channels: 7 }
    }
    pub fn quad(a: P, b: P, c: P) -> Edge {
        // A control point on the line between the ends: the curve runs along it.
        let (ab, ac) = (b - a, c - a);
        let along = ab.dot(ac);
        if ab.cross(ac).abs() <= SAME * ac.length().max(SAME) && along >= 0.0 && along <= ac.dot(ac) {
            return Edge::line(a, c);
        }
        Edge { p: [a, b, c, c], degree: 2, channels: 7 }
    }
    pub fn cubic(a: P, b: P, c: P, d: P) -> Edge {
        Edge { p: [a, b, c, d], degree: 3, channels: 7 }
    }
    fn first(&self) -> P {
        self.p[0]
    }
    fn last(&self) -> P {
        self.p[self.degree]
    }
    fn set_last(&mut self, at: P) {
        for p in &mut self.p[self.degree..] {
            *p = at;
        }
    }
    pub fn at(&self, t: f64) -> P {
        let p = &self.p;
        match self.degree {
            1 => p[0].mix(p[1], t),
            2 => p[0].mix(p[1], t).mix(p[1].mix(p[2], t), t),
            _ => {
                let (a, b, c) = (p[0].mix(p[1], t), p[1].mix(p[2], t), p[2].mix(p[3], t));
                a.mix(b, t).mix(b.mix(c, t), t)
            }
        }
    }
    /// The way the edge runs at `t` (not a unit). Where control points lie on each other, towards the next one that does not.
    fn way(&self, t: f64) -> P {
        let p = &self.p;
        let d = match self.degree {
            1 => p[1] - p[0],
            2 => (p[1] - p[0]).mix(p[2] - p[1], t),
            _ => (p[1] - p[0]).mix(p[2] - p[1], t).mix((p[2] - p[1]).mix(p[3] - p[2], t), t),
        };
        if d.length() > SAME * SAME {
            return d;
        }
        if t < 0.5 {
            p[1..=self.degree].iter().map(|&q| q - p[0]).find(|d| d.length() > SAME).unwrap_or_default()
        } else {
            let end = self.last();
            p[..self.degree].iter().rev().map(|&q| end - q).find(|d| d.length() > SAME).unwrap_or_default()
        }
    }
    /// The part from `from` to `to`: each of its control points is the curve's polar form at a choice of the two.
    fn part(&self, from: f64, to: f64) -> Edge {
        let polar = |ts: &[f64]| {
            let mut q = self.p;
            for (round, &t) in ts.iter().enumerate() {
                for i in 0..self.degree - round {
                    q[i] = q[i].mix(q[i + 1], t);
                }
            }
            q[0]
        };
        let mut out = *self;
        for (i, p) in out.p.iter_mut().enumerate() {
            let ends = i.min(self.degree);
            let ts: [f64; 3] = std::array::from_fn(|k| if k < self.degree - ends { from } else { to });
            *p = polar(&ts[..self.degree]);
        }
        out
    }
    fn reversed(&self) -> Edge {
        let mut out = *self;
        out.p[..=self.degree].reverse();
        let end = out.p[self.degree];
        out.set_last(end);
        out
    }
    /// Its control points' box: left, top, right, bottom.
    fn bounds(&self) -> [f64; 4] {
        self.p[..=self.degree].iter().fold(NO_BOX, |b, &q| with(b, q))
    }
    /// The places (0 to 1) where the edge may be nearest to `q`, beside its ends.
    fn places(&self, q: P, out: &mut Vec<f64>) {
        let p = &self.p;
        out.clear();
        match self.degree {
            1 => {
                let d = p[1] - p[0];
                out.push((q - p[0]).dot(d) / d.dot(d));
            }
            2 => {
                // (B(t) - q) . B'(t) = 0, with B = p0 + 2 a t + b t^2.
                let (o, a) = (p[0] - q, p[1] - p[0]);
                let b = p[2] - p[1] - a;
                roots(b.dot(b), 3.0 * a.dot(b), 2.0 * a.dot(a) + o.dot(b), o.dot(a), out);
            }
            _ => {
                // The same is of the fifth degree for a cubic: each change of its sign over even steps, halved down.
                let f = |t: f64| (self.at(t) - q).dot(self.way(t));
                const STEPS: usize = 16;
                let mut before = f(0.0);
                for i in 1..=STEPS {
                    let (mut lo, mut hi) = ((i - 1) as f64 / STEPS as f64, i as f64 / STEPS as f64);
                    let after = f(hi);
                    if (before < 0.0) != (after < 0.0) {
                        for _ in 0..40 {
                            let mid = 0.5 * (lo + hi);
                            if (f(mid) < 0.0) == (before < 0.0) {
                                lo = mid;
                            } else {
                                hi = mid;
                            }
                        }
                        out.push(0.5 * (lo + hi));
                    }
                    before = after;
                }
            }
        }
        out.retain(|t| *t > 0.0 && *t < 1.0);
    }
    fn near(&self, q: P, places: &mut Vec<f64>) -> Near {
        self.places(q, places);
        let side = |at: P, way: P| if way.cross(q - at) < 0.0 { -1.0 } else { 1.0 };
        let mut best = Near::FAR;
        for (t, at) in [(0.0, self.first()), (1.0, self.last())] {
            let (way, to) = (self.way(t), q - at);
            let past = if t == 0.0 { -way.dot(to) } else { way.dot(to) };
            let found = Near {
                distance: side(at, way) * to.length(),
                aslant: way.unit().dot(to.unit()).abs(),
                t: if past <= 0.0 { t } else if t == 0.0 { -1.0 } else { 2.0 },
            };
            if found.nearer(&best) {
                best = found;
            }
        }
        for &t in places.iter() {
            let at = self.at(t);
            let l = (q - at).length();
            if l <= best.distance.abs() {
                best = Near { distance: side(at, self.way(t)) * l, aslant: 0.0, t };
            }
        }
        best
    }
    /// `near`'s distance with the edge carried on straight past its ends: what keeps a corner's two sides straight.
    fn carried_on(&self, q: P, near: &Near) -> f64 {
        let past = if near.t < 0.0 {
            self.way(0.0).unit().cross(q - self.first())
        } else if near.t > 1.0 {
            self.way(1.0).unit().cross(q - self.last())
        } else {
            return near.distance;
        };
        if past.abs() <= near.distance.abs() {
            past
        } else {
            near.distance
        }
    }
    /// The places where the edge turns back along one axis.
    fn turns(&self, axis: fn(P) -> f64, out: &mut Vec<f64>) {
        let step = |i: usize| axis(self.p[i + 1]) - axis(self.p[i]);
        match self.degree {
            1 => {}
            2 => {
                let (a, b) = (step(0), step(1));
                if a != b {
                    out.push(a / (a - b));
                }
            }
            _ => {
                let (a, b, c) = (step(0), step(1), step(2));
                roots(0.0, a - 2.0 * b + c, 2.0 * (b - a), a, out);
            }
        }
        out.retain(|t| *t > 0.0 && *t < 1.0);
    }
    /// Where it crosses the level line at `y`: each x, and +1 where it goes down, -1 up. Cut where it turns back each part
    /// crosses at most once, and a part's ends count half open: a corner on the line is crossed once or not at all.
    fn crossings(&self, y: f64, places: &mut Vec<f64>, out: &mut Vec<(f64, i32)>) {
        places.clear();
        self.turns(|q| q.y, places);
        places.sort_by(f64::total_cmp);
        places.push(1.0);
        let (mut from, mut from_y) = (0.0, self.first().y);
        for &to in places.iter() {
            let to_y = if to == 1.0 { self.last().y } else { self.at(to).y };
            if (from_y <= y) != (to_y <= y) {
                let (mut lo, mut hi) = (from, to);
                if self.degree == 1 {
                    lo = (y - from_y) / (to_y - from_y);
                    hi = lo;
                }
                while hi - lo > 1.0e-9 {
                    let mid = 0.5 * (lo + hi);
                    if (self.at(mid).y <= y) == (from_y <= y) {
                        lo = mid;
                    } else {
                        hi = mid;
                    }
                }
                out.push((self.at(0.5 * (lo + hi)).x, if to_y > from_y { 1 } else { -1 }));
            }
            (from, from_y) = (to, to_y);
        }
    }
}

const NO_BOX: [f64; 4] = [f64::INFINITY, f64::INFINITY, f64::NEG_INFINITY, f64::NEG_INFINITY];

fn with(b: [f64; 4], q: P) -> [f64; 4] {
    [b[0].min(q.x), b[1].min(q.y), b[2].max(q.x), b[3].max(q.y)]
}

/// The real roots of a t^3 + b t^2 + c t + d, added to `out`.
fn roots(a: f64, b: f64, c: f64, d: f64, out: &mut Vec<f64>) {
    let size = a.abs().max(b.abs()).max(c.abs()).max(d.abs());
    if size == 0.0 {
        return;
    }
    let tiny = size * 1.0e-12;
    if a.abs() <= tiny {
        if b.abs() <= tiny {
            if c.abs() > tiny {
                out.push(-d / c);
            }
            return;
        }
        let under = c * c - 4.0 * b * d;
        if under >= 0.0 {
            // The larger root first, without taking two near numbers from each other.
            let q = -0.5 * (c + if c < 0.0 { -under.sqrt() } else { under.sqrt() });
            out.push(q / b);
            if q != 0.0 {
                out.push(d / q);
            }
        }
        return;
    }
    let (b, c, d) = (b / a, c / a, d / a);
    let q = (b * b - 3.0 * c) / 9.0;
    let r = (b * (2.0 * b * b - 9.0 * c) + 27.0 * d) / 54.0;
    let third = b / 3.0;
    if r * r < q * q * q {
        let turn = (r / (q * q * q).sqrt()).clamp(-1.0, 1.0).acos();
        for k in [-1.0, 0.0, 1.0] {
            out.push(-2.0 * q.sqrt() * ((turn + k * std::f64::consts::TAU) / 3.0).cos() - third);
        }
    } else {
        let big = -(r.abs() + (r * r - q * q * q).max(0.0).sqrt()).cbrt() * if r < 0.0 { -1.0 } else { 1.0 };
        let small = if big == 0.0 { 0.0 } else { q / big };
        out.push(big + small - third);
        if (big - small).abs() <= 1.0e-9 * (1.0 + big.abs()) {
            out.push(-0.5 * (big + small) - third);
        }
    }
}

/// A glyph's outline as the boundary of its ink: closed contours, none crossing another, each with the ink on the side where
/// `Near::distance` is positive. Texels, the pen at the origin, y down.
#[derive(Clone, Debug, Default)]
pub struct Shape {
    contours: Vec<Vec<Edge>>,
}

/// Reads an outline into contours, scaled, with y down.
struct Reader {
    scale: f64,
    contours: Vec<Vec<Edge>>,
    start: P,
    at: P,
}

impl Reader {
    fn map(&self, x: f32, y: f32) -> P {
        P::new(f64::from(x) * self.scale, -f64::from(y) * self.scale)
    }
    fn push(&mut self, edge: Edge) {
        // Its points all in one place: no edge.
        if edge.p.iter().any(|&q| (q - edge.p[0]).length() > SAME) {
            if let Some(contour) = self.contours.last_mut() {
                contour.push(edge);
            }
            self.at = edge.last();
        }
    }
    fn end(&mut self) {
        if (self.at - self.start).length() > SAME {
            self.push(Edge::line(self.at, self.start));
        } else if let Some(last) = self.contours.last_mut().and_then(|c| c.last_mut()) {
            last.set_last(self.start);
        }
        self.at = self.start;
    }
}

impl OutlineBuilder for Reader {
    fn move_to(&mut self, x: f32, y: f32) {
        self.end();
        self.start = self.map(x, y);
        self.at = self.start;
        self.contours.push(Vec::new());
    }
    fn line_to(&mut self, x: f32, y: f32) {
        self.push(Edge::line(self.at, self.map(x, y)));
    }
    fn quad_to(&mut self, x1: f32, y1: f32, x: f32, y: f32) {
        self.push(Edge::quad(self.at, self.map(x1, y1), self.map(x, y)));
    }
    fn curve_to(&mut self, x1: f32, y1: f32, x2: f32, y2: f32, x: f32, y: f32) {
        self.push(Edge::cubic(self.at, self.map(x1, y1), self.map(x2, y2), self.map(x, y)));
    }
    fn close(&mut self) {
        self.end();
    }
}

impl Shape {
    /// A glyph's shape at EM texels an em; None for one with no ink (a space).
    pub fn of(face: &Face, glyph: GlyphId) -> Option<Shape> {
        let mut reader = Reader { scale: f64::from(EM) / f64::from(face.units_per_em().max(1)), contours: Vec::new(), start: P::default(), at: P::default() };
        face.outline_glyph(glyph, &mut reader)?;
        reader.end();
        let shape = Shape::filled(reader.contours);
        (!shape.contours.is_empty()).then_some(shape)
    }

    /// The boundary of what `contours` fill by the nonzero rule.
    pub fn filled(mut contours: Vec<Vec<Edge>>) -> Shape {
        contours.retain(|c| !c.is_empty());
        let pieces = cut_at_crossings(&contours);
        let winding = Winding::of(&contours);
        // Whether there is ink on the one side and on the other of each piece's middle.
        let sides: Vec<Vec<(bool, bool)>> = pieces
            .iter()
            .map(|contour| {
                contour
                    .iter()
                    .map(|piece| {
                        let (at, way) = (piece.at(0.5), piece.way(0.5).unit());
                        let aside = P::new(-way.y, way.x) * (8.0 * SAME);
                        (winding.at(at + aside) != 0, winding.at(at - aside) != 0)
                    })
                    .collect()
            })
            .collect();
        let whole = pieces.iter().zip(&contours).all(|(a, b)| a.len() == b.len())
            && sides.iter().all(|contour| contour.iter().all(|&s| s.0 != s.1 && s == contour[0]));
        if whole {
            // Nothing crosses: each contour as the font has it, turned round where its ink is on the other side.
            for (contour, sides) in contours.iter_mut().zip(&sides) {
                if !sides[0].0 {
                    contour.reverse();
                    contour.iter_mut().for_each(|e| *e = e.reversed());
                }
            }
            return Shape { contours };
        }
        let kept = pieces.iter().flatten().zip(sides.iter().flatten()).filter(|(_, s)| s.0 != s.1).map(|(e, s)| if s.0 { *e } else { e.reversed() });
        Shape { contours: chained(kept.collect()) }
    }

    /// The ink's box: left, top, right, bottom.
    pub fn bounds(&self) -> [f64; 4] {
        let mut b = NO_BOX;
        let mut places = Vec::new();
        for e in self.contours.iter().flatten() {
            b = with(with(b, e.first()), e.last());
            for axis in [|q: P| q.x, |q: P| q.y] {
                places.clear();
                e.turns(axis, &mut places);
                b = places.iter().fold(b, |b, &t| with(b, e.at(t)));
            }
        }
        b
    }

    /// The signed distance from `q` to the nearest place of the outline, positive in the ink.
    pub fn distance(&self, q: P) -> f64 {
        let mut places = Vec::new();
        let mut best = Near::FAR;
        for e in self.contours.iter().flatten() {
            let near = e.near(q, &mut places);
            if near.nearer(&best) {
                best = near;
            }
        }
        best.distance
    }

    /// The ink along the level line at `y`: where each stretch of it starts and ends, from left to right.
    pub fn spans(&self, y: f64) -> Vec<(f64, f64)> {
        let (mut places, mut crossings) = (Vec::new(), Vec::new());
        for e in self.contours.iter().flatten() {
            e.crossings(y, &mut places, &mut crossings);
        }
        crossings.sort_by(|a, b| a.0.total_cmp(&b.0));
        let (mut spans, mut turns, mut from) = (Vec::new(), 0, 0.0);
        for (x, way) in crossings {
            let before = turns;
            turns += way;
            if before == 0 {
                from = x;
            } else if turns == 0 {
                spans.push((from, x));
            }
        }
        spans
    }
}

/// How often contours go round a point.
struct Winding<'a> {
    edges: Vec<(&'a Edge, [f64; 4])>,
}

impl<'a> Winding<'a> {
    fn of(contours: &'a [Vec<Edge>]) -> Winding<'a> {
        Winding { edges: contours.iter().flatten().map(|e| (e, e.bounds())).collect() }
    }
    fn at(&self, q: P) -> i32 {
        let (mut places, mut crossings) = (Vec::new(), Vec::new());
        for (e, b) in &self.edges {
            if q.y >= b[1] && q.y <= b[3] && b[0] <= q.x {
                e.crossings(q.y, &mut places, &mut crossings);
            }
        }
        crossings.iter().filter(|c| c.0 <= q.x).map(|c| c.1).sum()
    }
}

/// Where two edges cross or touch, as places on each.
fn meetings(a: &Edge, b: &Edge, out: &mut Vec<(f64, f64)>) {
    fn apart(a: &[f64; 4], b: &[f64; 4]) -> bool {
        a[0] > b[2] || b[0] > a[2] || a[1] > b[3] || b[1] > a[3]
    }
    fn look(a: &Edge, b: &Edge, ta: (f64, f64), tb: (f64, f64), out: &mut Vec<(f64, f64)>) {
        let (ba, bb) = (a.part(ta.0, ta.1).bounds(), b.part(tb.0, tb.1).bounds());
        if apart(&ba, &bb) || out.len() > 64 {
            return;
        }
        let size = |b: &[f64; 4]| (b[2] - b[0]).max(b[3] - b[1]);
        let (sa, sb) = (size(&ba), size(&bb));
        if sa.max(sb) < SAME {
            let found = (0.5 * (ta.0 + ta.1), 0.5 * (tb.0 + tb.1));
            let at = a.at(found.0);
            if out.iter().all(|o| (a.at(o.0) - at).length() > 4.0 * SAME) {
                out.push(found);
            }
            return;
        }
        let half = |t: (f64, f64)| [(t.0, 0.5 * (t.0 + t.1)), (0.5 * (t.0 + t.1), t.1)];
        for k in 0..2 {
            if sa >= sb {
                look(a, b, half(ta)[k], tb, out);
            } else {
                look(a, b, ta, half(tb)[k], out);
            }
        }
    }
    if a.degree == 1 && b.degree == 1 {
        let (d, e, o) = (a.p[1] - a.p[0], b.p[1] - b.p[0], b.p[0] - a.p[0]);
        let across = d.cross(e);
        let mut keep = |t: f64, u: f64| {
            if (0.0..=1.0).contains(&t) && (0.0..=1.0).contains(&u) {
                out.push((t, u));
            }
        };
        if across.abs() > 1.0e-9 * d.length() * e.length() {
            keep(o.cross(e) / across, o.cross(d) / across);
        } else if d.cross(o).abs() <= SAME * d.length() {
            // Along each other: where the ends of each lie on the other.
            let on = |p: P, q: &Edge| (p - q.p[0]).dot(q.p[1] - q.p[0]) / (q.p[1] - q.p[0]).dot(q.p[1] - q.p[0]);
            keep(0.0, on(a.p[0], b));
            keep(1.0, on(a.p[1], b));
            keep(on(b.p[0], a), 0.0);
            keep(on(b.p[1], a), 1.0);
        }
        return;
    }
    look(a, b, (0.0, 1.0), (0.0, 1.0), out);
}

/// Every contour's edges, cut where another edge crosses or touches them; all sides of a cut share its point exactly.
fn cut_at_crossings(contours: &[Vec<Edge>]) -> Vec<Vec<Edge>> {
    let flat: Vec<&Edge> = contours.iter().flatten().collect();
    let boxes: Vec<[f64; 4]> = flat.iter().map(|e| e.bounds()).collect();
    let mut cuts: Vec<Vec<(f64, P)>> = vec![Vec::new(); flat.len()];
    let mut found = Vec::new();
    for i in 0..flat.len() {
        for j in i + 1..flat.len() {
            let (a, b) = (&boxes[i], &boxes[j]);
            if a[0] > b[2] + SAME || b[0] > a[2] + SAME || a[1] > b[3] + SAME || b[1] > a[3] + SAME {
                continue;
            }
            found.clear();
            meetings(flat[i], flat[j], &mut found);
            for &(t, u) in &found {
                let at = flat[i].at(t).mix(flat[j].at(u), 0.5);
                // At an end of either, that end is the point.
                let ends = [flat[i].first(), flat[i].last(), flat[j].first(), flat[j].last()];
                let at = ends.into_iter().find(|&e| (e - at).length() <= 4.0 * SAME).unwrap_or(at);
                for (k, t) in [(i, t), (j, u)] {
                    if (at - flat[k].first()).length() > 8.0 * SAME && (at - flat[k].last()).length() > 8.0 * SAME {
                        cuts[k].push((t, at));
                    }
                }
            }
        }
    }
    let mut index = 0;
    contours
        .iter()
        .map(|contour| {
            let mut out = Vec::new();
            for edge in contour {
                let cuts = &mut cuts[index];
                index += 1;
                cuts.sort_by(|a, b| a.0.total_cmp(&b.0));
                cuts.dedup_by(|a, b| (a.1 - b.1).length() <= 8.0 * SAME);
                if cuts.is_empty() {
                    out.push(*edge);
                    continue;
                }
                let (mut from, mut start) = (0.0, edge.first());
                for &(t, p) in cuts.iter().chain(std::iter::once(&(1.0, edge.last()))) {
                    let mut part = edge.part(from, t);
                    part.p[0] = start;
                    part.set_last(p);
                    out.push(part);
                    (from, start) = (t, p);
                }
            }
            out
        })
        .collect()
}

/// Pieces, each with its ink on the positive side, joined into closed contours end to start. Two that lie on each other are
/// one.
fn chained(pieces: Vec<Edge>) -> Vec<Vec<Edge>> {
    let near = |a: P, b: P| (a - b).length() <= 16.0 * SAME;
    let mut single: Vec<Edge> = Vec::with_capacity(pieces.len());
    for e in pieces {
        if !single.iter().any(|o| near(o.first(), e.first()) && near(o.last(), e.last()) && near(o.at(0.5), e.at(0.5))) {
            single.push(e);
        }
    }
    let mut contours = Vec::new();
    while let Some(first) = single.pop() {
        let mut contour = vec![first];
        loop {
            let last = contour[contour.len() - 1];
            if near(last.last(), first.first()) {
                break;
            }
            // Of several that go on from here, the one that turns most towards the ink: the contours stay apart.
            let way = last.way(1.0).unit();
            let turn = |e: &Edge| {
                let next = e.way(0.0).unit();
                way.cross(next).atan2(way.dot(next))
            };
            let next = (0..single.len()).filter(|&i| near(single[i].first(), last.last())).max_by(|&a, &b| turn(&single[a]).total_cmp(&turn(&single[b])));
            let Some(i) = next else { break };
            let mut e = single.swap_remove(i);
            e.p[0] = last.last();
            contour.push(e);
        }
        contours.push(contour);
    }
    contours
}

/// Gives each contour's edges their channels: one with no corner all three; one with corners two of them from corner to
/// corner, the next stretch another two.
fn colour(shape: &mut Shape) {
    const PAIRS: [u8; 3] = [0b011, 0b110, 0b101];
    for contour in &mut shape.contours {
        let n = contour.len();
        let corner = |a: &Edge, b: &Edge| {
            let (a, b) = (a.way(1.0).unit(), b.way(0.0).unit());
            a.dot(b) <= 0.0 || a.cross(b).abs() > CORNER
        };
        let corners: Vec<usize> = (0..n).filter(|&i| corner(&contour[(i + n - 1) % n], &contour[i])).collect();
        match corners.len() {
            0 => contour.iter_mut().for_each(|e| e.channels = 7),
            1 => {
                // One corner: three stretches, the one across from it in all channels, so that its two sides differ.
                contour.rotate_left(corners[0]);
                if n < 3 {
                    *contour = contour.iter().flat_map(|e| (0..3).map(|i| e.part(f64::from(i) / 3.0, f64::from(i + 1) / 3.0))).collect();
                }
                let n = contour.len();
                for (i, e) in contour.iter_mut().enumerate() {
                    e.channels = [PAIRS[0], 7, PAIRS[1]][3 * i / n];
                }
            }
            stretches => {
                contour.rotate_left(corners[0]);
                let mut stretch = 0;
                for (i, e) in contour.iter_mut().enumerate() {
                    if i > 0 && corners.contains(&((i + corners[0]) % n)) {
                        stretch += 1;
                    }
                    // The last stretch meets the first: not the same two.
                    let k = if stretch + 1 == stretches && stretch % 3 == 0 { 1 } else { stretch % 3 };
                    e.channels = PAIRS[k];
                }
            }
        }
    }
}

/// A glyph's field: `width` x `height` texels (red, green, blue, alpha), the first one's corner at (`left`, `top`) from the
/// pen on the baseline, y down.
#[derive(Clone, Debug, PartialEq)]
pub struct Field {
    pub left: f64,
    pub top: f64,
    pub width: usize,
    pub height: usize,
    pub texels: Vec<[u8; 4]>,
}

/// The middle one of a texel's three distances.
pub fn median(t: [f64; 3]) -> f64 {
    t[0].max(t[1]).min(t[0].min(t[1]).max(t[2]))
}

fn stored(distance: f64) -> u8 {
    ((distance / f64::from(RANGE) + 0.5).clamp(0.0, 1.0) * 255.0).round() as u8
}

impl Field {
    /// The field of `shape` with SPREAD texels around its ink on every side.
    pub fn of(mut shape: Shape) -> Field {
        colour(&mut shape);
        let b = shape.bounds();
        // A hair under a whole texel is none more: the same outline gives the same size whatever its last digits.
        let texels = |ink: f64| (ink + f64::from(2 * SPREAD) - SAME).ceil() as usize;
        let (width, height) = (texels(b[2] - b[0]), texels(b[3] - b[1]));
        let mut field = Field {
            left: 0.5 * (b[0] + b[2] - width as f64),
            top: 0.5 * (b[1] + b[3] - height as f64),
            width,
            height,
            texels: vec![[0; 4]; width * height],
        };
        let edges: Vec<(Edge, [f64; 4])> = shape.contours.iter().flatten().map(|e| (*e, e.bounds())).collect();
        let mut places = Vec::new();
        for y in 0..height {
            for x in 0..width {
                let q = field.place(x as f64, y as f64);
                let mut best = [(Near::FAR, 0usize); 4];
                for (i, (e, b)) in edges.iter().enumerate() {
                    let channels = e.channels | 8;
                    // No nearer than its box: left out when every channel it is in has a nearer edge.
                    let (dx, dy) = ((b[0] - q.x).max(q.x - b[2]).max(0.0), (b[1] - q.y).max(q.y - b[3]).max(0.0));
                    let farthest = (0..4).filter(|c| channels & (1 << c) != 0).map(|c| best[c].0.distance.abs()).fold(0.0, f64::max);
                    if (dx * dx + dy * dy).sqrt() > farthest + SAME {
                        continue;
                    }
                    let near = e.near(q, &mut places);
                    for (c, slot) in best.iter_mut().enumerate() {
                        if channels & (1 << c) != 0 && near.nearer(&slot.0) {
                            *slot = (near, i);
                        }
                    }
                }
                let carried = |c: usize| stored(edges[best[c].1].0.carried_on(q, &best[c].0));
                field.texels[y * width + x] = [carried(0), carried(1), carried(2), stored(best[3].0.distance)];
            }
        }
        field.settle(&shape);
        field
    }

    /// Where texel (x, y)'s middle is.
    fn place(&self, x: f64, y: f64) -> P {
        P::new(self.left + x + 0.5, self.top + y + 0.5)
    }

    /// The four values at a place, between the texels as the graphics card reads them; past the field, its edge's.
    pub fn read(&self, q: P) -> [f64; 4] {
        let (x, y) = (q.x - self.left - 0.5, q.y - self.top - 0.5);
        let (fx, fy) = (x - x.floor(), y - y.floor());
        let at = |dx: f64, dy: f64| {
            let cx = (x.floor() + dx).clamp(0.0, self.width as f64 - 1.0) as usize;
            let cy = (y.floor() + dy).clamp(0.0, self.height as f64 - 1.0) as usize;
            self.texels[cy * self.width + cx]
        };
        let corners = [at(0.0, 0.0), at(1.0, 0.0), at(0.0, 1.0), at(1.0, 1.0)];
        std::array::from_fn(|c| {
            let v = corners.map(|t| f64::from(t[c]) / 255.0);
            (v[0] * (1.0 - fx) + v[1] * fx) * (1.0 - fy) + (v[2] * (1.0 - fx) + v[3] * fx) * fy
        })
    }

    /// Looks between the texels for places the median draws wrongly by more than WRONG, and gives the texels around each the
    /// true distance in all channels, until there is none. Returns how many texels it changed.
    fn settle(&mut self, shape: &Shape) -> usize {
        let (across, down) = ((self.width - 1) * BETWEEN, (self.height - 1) * BETWEEN);
        let offset = |i: usize| (i as f64 + 0.5) / BETWEEN as f64;
        // Where the ink really is, at every place looked at.
        let mut inked = vec![false; across * down];
        for (j, row) in inked.chunks_exact_mut(across).enumerate() {
            for (from, to) in shape.spans(self.top + 0.5 + offset(j)) {
                for (i, inked) in row.iter_mut().enumerate() {
                    let x = self.left + 0.5 + offset(i);
                    *inked |= x >= from && x < to;
                }
            }
        }
        let mut changed = 0;
        loop {
            let mut wrong = vec![false; self.texels.len()];
            for j in 0..down {
                for i in 0..across {
                    let t = j / BETWEEN * self.width + i / BETWEEN;
                    let four = [t, t + 1, t + self.width, t + self.width + 1];
                    if four.iter().all(|&t| wrong[t] || self.single(t)) {
                        continue;
                    }
                    let q = self.place(offset(i), offset(j));
                    let v = self.read(q);
                    if (median([v[0], v[1], v[2]]) >= 0.5) != inked[j * across + i] && shape.distance(q).abs() > WRONG {
                        four.iter().for_each(|&t| wrong[t] = true);
                    }
                }
            }
            let mut now = 0;
            for t in (0..wrong.len()).filter(|&t| wrong[t]) {
                if !self.single(t) {
                    self.texels[t] = [self.texels[t][3]; 4];
                    now += 1;
                }
            }
            if now == 0 {
                return changed;
            }
            changed += now;
        }
    }

    /// Whether a texel holds one distance in all its channels.
    fn single(&self, t: usize) -> bool {
        let t = self.texels[t];
        t == [t[3]; 4]
    }
}

#[cfg(test)]
#[path = "font_mtsdf_tests.rs"]
mod tests;
