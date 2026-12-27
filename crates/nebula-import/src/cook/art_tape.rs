// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! A split's art (art_split.rs) as a list of steps, for reading it at many points.
//!
//! The expressions share their parts, and walked as trees each part was worked out as often as it is named, the maps at
//! every channel of every place they stand in: some hundred texels were fetched for one of a sky's, whose cook took five
//! minutes of a processor's time and more. Here each part is worked out once a point, by the same operation on the same
//! numbers, so what comes out is the walk's to the last bit (`Arena::run`, `run_open`, `Split::taken`). What only a branch
//! not taken needs is worked out as well: nothing hangs on it.

use super::art_split::{Arena, Atom, Fetch, Id, Node, Row, Split, Sum};
use std::collections::HashMap;

/// The place of a value among a point's.
type Place = u32;

/// One value from others; its own place beside it.
#[derive(Clone, Copy)]
enum Step {
    Add(Place, Place),
    Mul(Place, Place),
    Clamp(Place),
    Wrap(Place),
    Greater([Place; 3], [Place; 3], Place),
    Equal([Place; 3], [Place; 3], Place),
    /// Its lower end alone held (`run_open` of a clamp).
    NotUnder(Place),
    /// A product, of its factors' open values where neither is below 0, else as it is.
    Open { factors: [Place; 2], open: [Place; 2], held: Place },
}

enum Factor {
    One,
    Place(Place),
    Gate(usize),
}

/// A sum of products, each with its surface factor.
type Terms = Vec<(Vec<Factor>, Place)>;

struct Gate {
    equal: bool,
    left: Vec<Terms>,
    right: Vec<Terms>,
}

/// What a material's dark glow takes from its colour (`Split::taken`): its sums with every picture black, and as they are.
struct Taken {
    dark: [Terms; 3],
    glow: [Terms; 3],
}

pub(super) struct Tape {
    /// Every place's value before a point: the numbers and the constants stand, the rest is written.
    start: Vec<f64>,
    /// The maps read, each once, and the place of each channel that is.
    pub(super) reads: Vec<(Fetch, [Option<Place>; 4])>,
    vertex: Vec<((u8, u8), Place)>,
    steps: Vec<(Step, Place)>,
    gates: Vec<Gate>,
    held: [Place; 4],
    open: [Place; 3],
    taken: Option<Taken>,
}

/// A material's own numbers: its rows, and a ramp's brightest texel.
pub(super) trait Constants {
    fn row(&self, row: Row) -> f64;
    fn ramp_top(&self, map: u8, channel: u8) -> f64;
}

/// Writes the tape. A node has the same value wherever it stands, so it is given one place, by its arena, by whether the
/// pictures are black, and by whether its last clamp is open.
struct Writer<'a> {
    split: &'a Split,
    constants: &'a dyn Constants,
    tape: Tape,
    places: HashMap<(bool, bool, bool, Id), Place>,
    zero: Place,
}

impl Tape {
    pub(super) fn new(split: &Split, constants: &dyn Constants) -> Tape {
        let tape = Tape { start: vec![0.0], reads: Vec::new(), vertex: Vec::new(), steps: Vec::new(), gates: Vec::new(), held: [0; 4], open: [0; 3], taken: None };
        let mut w = Writer { split, constants, tape, places: HashMap::new(), zero: 0 };
        w.tape.held = split.art.map(|id| w.place(true, false, id));
        w.tape.open = [split.art[0], split.art[1], split.art[2]].map(|id| w.open(id));
        if split.lit {
            let dark = [0, 1, 2].map(|c: usize| w.terms(&split.glow[c], true));
            let glow = [0, 1, 2].map(|c: usize| w.terms(&split.glow[c], false));
            w.tape.taken = Some(Taken { dark, glow });
        }
        w.tape
    }

    /// The values of `N` points side by side, to write into.
    pub(super) fn values<const N: usize>(&self) -> Vec<[f64; N]> {
        self.start.iter().map(|&v| [v; N]).collect()
    }

    /// The art at `N` points (Art::sample), each as it is alone: a step's numbers stand side by side, so the processor
    /// takes some at once. `values` as `values()` gave them or earlier points left them; `maps` gives a read map's
    /// channels and `vertex` a vertex colour's channel, at each point.
    #[inline(always)]
    pub(super) fn run<const N: usize>(
        &self,
        values: &mut [[f64; N]],
        maps: impl Fn(usize, Fetch) -> [[f64; N]; 4],
        vertex: impl Fn(usize, usize) -> [f64; N],
    ) -> [([f64; 4], [f64; 3]); N] {
        use std::array::from_fn;
        for (n, &(fetch, places)) in self.reads.iter().enumerate() {
            let texel = maps(n, fetch);
            for (place, v) in places.into_iter().zip(texel) {
                if let Some(place) = place {
                    values[place as usize] = v;
                }
            }
        }
        for &((n, c), place) in &self.vertex {
            values[place as usize] = vertex(usize::from(n & 1), usize::from(c & 3));
        }
        for &(step, to) in &self.steps {
            let of = |place: Place| values[place as usize];
            values[to as usize] = match step {
                Step::Add(a, b) => { let (a, b) = (of(a), of(b)); from_fn(|n| a[n] + b[n]) }
                Step::Mul(a, b) => { let (a, b) = (of(a), of(b)); from_fn(|n| a[n] * b[n]) }
                Step::Clamp(a) => of(a).map(|v| v.clamp(0.0, 1.0)),
                Step::Wrap(a) => of(a).map(super::art_split::wrapped),
                Step::Greater(a, b, v) => { let (a, b, v) = (a.map(of), b.map(of), of(v)); from_fn(|n| if a.map(|a| a[n]) > b.map(|b| b[n]) { v[n] } else { 0.0 }) }
                Step::Equal(a, b, v) => { let (a, b, v) = (a.map(of), b.map(of), of(v)); from_fn(|n| if a.map(|a| a[n]) == b.map(|b| b[n]) { v[n] } else { 0.0 }) }
                Step::NotUnder(a) => of(a).map(|v| v.max(0.0)),
                Step::Open { factors: [a, b], open, held } => {
                    let (a, b, open, held) = (of(a), of(b), open.map(of), of(held));
                    from_fn(|n| if a[n] >= 0.0 && b[n] >= 0.0 { open[0][n] * open[1][n] } else { held[n] })
                }
            };
        }
        from_fn(|n| self.shown(&|place| values[place as usize][n]))
    }

    /// The art's colour and alpha, and its colour before the last clamp, from a point's values.
    fn shown(&self, of: &dyn Fn(Place) -> f64) -> ([f64; 4], [f64; 3]) {
        let (mut held, mut open) = (self.held.map(of), self.open.map(of));
        if let Some(taken) = &self.taken {
            let sum = |terms: &Terms| self.sum(terms, of);
            let less = [0, 1, 2].map(|c: usize| sum(&taken.dark[c]).min(0.0));
            let alike = less[0].max(less[1]).max(less[2]);
            let taken = [0, 1, 2].map(|c: usize| Split::taken_of(less[c], alike, sum(&taken.glow[c])));
            for c in 0..3 {
                if taken[c] != 0.0 {
                    (held[c], open[c]) = ((held[c] + taken[c]).max(0.0), (open[c] + taken[c]).max(0.0));
                }
            }
        }
        (held, open)
    }

    fn sum(&self, terms: &Terms, of: &dyn Fn(Place) -> f64) -> f64 {
        let factor = |f: &Factor| match *f {
            Factor::One => 1.0,
            Factor::Place(place) => of(place),
            Factor::Gate(n) => {
                let gate = &self.gates[n];
                let side = |all: &[Terms]| all.iter().map(|x| self.sum(x, of)).collect::<Vec<f64>>();
                let (l, r) = (side(&gate.left), side(&gate.right));
                f64::from(u8::from(if gate.equal { l == r } else { l > r }))
            }
        };
        terms.iter().map(|(factors, surface)| factors.iter().map(factor).product::<f64>() * of(*surface)).sum()
    }
}

impl Writer<'_> {
    fn number(&mut self, v: f64) -> Place {
        self.tape.start.push(v);
        (self.tape.start.len() - 1) as Place
    }

    fn step(&mut self, step: Step) -> Place {
        let place = self.number(0.0);
        self.tape.steps.push((step, place));
        place
    }

    fn vertex(&mut self, n: u8, c: u8) -> Place {
        let key = (n & 1, c & 3);
        match self.tape.vertex.iter().find(|v| v.0 == key) {
            Some(v) => v.1,
            None => {
                let place = self.number(0.0);
                self.tape.vertex.push((key, place));
                place
            }
        }
    }

    fn arena(&self, full: bool) -> &Arena {
        if full { &self.split.full } else { &self.split.arena }
    }

    /// A node of the art's arena (`full`) or of the sums', with its pictures or with every one black.
    fn place(&mut self, full: bool, dark: bool, id: Id) -> Place {
        let key = (full, dark, false, id);
        if let Some(&place) = self.places.get(&key) {
            return place;
        }
        let place = match self.arena(full).nodes[id as usize] {
            Node::Number(bits) => self.number(f64::from_bits(bits)),
            Node::Row(row) => {
                let v = self.constants.row(row);
                self.number(v)
            }
            Node::Map(_) | Node::RampTop(..) if dark => self.zero,
            Node::Map(fetch) => {
                let one = Fetch { channel: 0, ..fetch };
                let n = self.tape.reads.iter().position(|r| r.0 == one).unwrap_or_else(|| {
                    self.tape.reads.push((one, [None; 4]));
                    self.tape.reads.len() - 1
                });
                match self.tape.reads[n].1[usize::from(fetch.channel)] {
                    Some(place) => place,
                    None => {
                        let place = self.number(0.0);
                        self.tape.reads[n].1[usize::from(fetch.channel)] = Some(place);
                        place
                    }
                }
            }
            Node::RampTop(map, channel) => {
                let v = self.constants.ramp_top(map, channel);
                self.number(v)
            }
            Node::Vertex(n, c) => self.vertex(n, c),
            Node::Add(a, b) => {
                let step = Step::Add(self.place(full, dark, a), self.place(full, dark, b));
                self.step(step)
            }
            Node::Mul(a, b) => {
                let step = Step::Mul(self.place(full, dark, a), self.place(full, dark, b));
                self.step(step)
            }
            Node::Clamp(a) => {
                let step = Step::Clamp(self.place(full, dark, a));
                self.step(step)
            }
            Node::Wrap(a) => {
                let step = Step::Wrap(self.place(full, dark, a));
                self.step(step)
            }
            Node::Greater(a, b, v) => {
                let step = Step::Greater(self.key(full, dark, a), self.key(full, dark, b), self.place(full, dark, v));
                self.step(step)
            }
            Node::Equal(a, b, v) => {
                let step = Step::Equal(self.key(full, dark, a), self.key(full, dark, b), self.place(full, dark, v));
                self.step(step)
            }
            Node::Key(a, ..) => self.place(full, dark, a),
        };
        self.places.insert(key, place);
        place
    }

    fn key(&mut self, full: bool, dark: bool, id: Id) -> [Place; 3] {
        match self.arena(full).nodes[id as usize] {
            Node::Key(a, b, c) => [a, b, c].map(|id| self.place(full, dark, id)),
            _ => [self.place(full, dark, id), self.zero, self.zero],
        }
    }

    /// `Arena::run_open` of the art's arena.
    fn open(&mut self, id: Id) -> Place {
        let key = (true, false, true, id);
        if let Some(&place) = self.places.get(&key) {
            return place;
        }
        let nodes = &self.split.full.nodes;
        let place = match nodes[id as usize] {
            Node::Clamp(a) => {
                let step = Step::NotUnder(self.open(a));
                self.step(step)
            }
            Node::Wrap(a) if matches!(nodes[a as usize], Node::Clamp(_)) => self.open(a),
            Node::Mul(a, b) => {
                let step = Step::Open { factors: [a, b].map(|id| self.place(true, false, id)), open: [a, b].map(|id| self.open(id)), held: self.place(true, false, id) };
                self.step(step)
            }
            _ => self.place(true, false, id),
        };
        self.places.insert(key, place);
        place
    }

    fn terms(&mut self, sum: &Sum, dark: bool) -> Terms {
        sum.iter()
            .map(|(product, &surface)| {
                let factors = product
                    .iter()
                    .map(|&atom| match atom {
                        Atom::Vertex(n, c) => Factor::Place(self.vertex(n, c)),
                        Atom::Gate { number, .. } => {
                            let split = self.split;
                            let gate = &split.gates[number as usize];
                            let left = gate.left.iter().map(|x| self.terms(x, dark)).collect();
                            let right = gate.right.iter().map(|x| self.terms(x, dark)).collect();
                            self.tape.gates.push(Gate { equal: gate.equal, left, right });
                            Factor::Gate(self.tape.gates.len() - 1)
                        }
                        // At full light; nothing looked up by the view is left in the parts read here.
                        _ => Factor::One,
                    })
                    .collect();
                (factors, self.place(false, dark, surface))
            })
            .collect()
    }
}

#[cfg(test)]
mod tests {
    use super::super::art_split::{self, Inputs};
    use super::super::model_ir::{MaterialIr, StageIr};
    use super::*;

    struct Random(u64);

    impl Random {
        fn next(&mut self, most: usize) -> usize {
            self.0 = self.0.wrapping_mul(0x5851_F42D_4C95_7F2D).wrapping_add(0x1405_7B7E_F767_814F);
            (self.0 >> 33) as usize % most
        }
        fn share(&mut self) -> f64 {
            // The numbers the stages meet: ends, a half, bytes, and past both ends.
            [0.0, 1.0, 0.5, -0.0, self.next(256) as f64 / 255.0, self.next(1000) as f64 / 300.0 - 1.0][self.next(6)]
        }
    }

    /// Every leaf by its own number.
    struct Leaves {
        maps: [[[f64; 4]; 4]; 4],
        ramps: [[f64; 4]; 4],
        rows: [[f64; 4]; 4],
        vertex: [[f64; 4]; 2],
    }

    impl Inputs for Leaves {
        fn map(&self, f: Fetch) -> f64 {
            self.maps[f.map as usize][f.coord as usize][f.channel as usize]
        }
        fn ramp_top(&self, map: u8, channel: u8) -> f64 {
            self.ramps[map as usize][channel as usize]
        }
        fn row(&self, row: Row) -> f64 {
            match row {
                Row::Register(n, c) | Row::Constant(n, c) | Row::Material(n, c) => self.rows[n as usize][c as usize],
            }
        }
        fn atom(&self, atom: Atom) -> f64 {
            match atom {
                Atom::Vertex(n, c) => self.vertex[usize::from(n & 1)][usize::from(c & 3)],
                _ => 1.0,
            }
        }
    }

    impl Constants for Leaves {
        fn row(&self, row: Row) -> f64 {
            Inputs::row(self, row)
        }
        fn ramp_top(&self, map: u8, channel: u8) -> f64 {
            Inputs::ramp_top(self, map, channel)
        }
    }

    /// Any expression at all: every kind of node over any before it.
    fn arena(random: &mut Random, count: usize) -> Arena {
        let mut out = Arena::default();
        while out.nodes.len() < count {
            let (n, c) = (random.next(4) as u8, random.next(4) as u8);
            let any = |random: &mut Random| random.next(out.nodes.len().max(1)) as Id;
            let node = match (out.nodes.len(), random.next(13)) {
                (0, _) | (_, 0) => Node::Number(random.share().to_bits()),
                (_, 1) => Node::Row(Row::Register(n, c)),
                (_, 2) => Node::Map(Fetch { map: n, coord: random.next(4) as u8, warped: false, channel: c }),
                (_, 3) => Node::RampTop(n, c),
                (_, 4) => Node::Vertex(n & 1, c),
                (_, 5 | 6) => Node::Add(any(random), any(random)),
                (_, 7 | 8) => Node::Mul(any(random), any(random)),
                (_, 9) => Node::Clamp(any(random)),
                (_, 10) => Node::Wrap(any(random)),
                (_, 11) => Node::Greater(any(random), any(random), any(random)),
                (_, _) => if random.next(2) == 0 { Node::Equal(any(random), any(random), any(random)) } else { Node::Key(any(random), any(random), any(random)) },
            };
            out.put(node);
        }
        out
    }

    fn sum(random: &mut Random, nodes: usize, gates: usize) -> Sum {
        (0..random.next(4))
            .map(|_| {
                let product = (0..random.next(4))
                    .map(|_| match random.next(3 + usize::from(gates > 0)) {
                        0 => Atom::Vertex(random.next(2) as u8, random.next(4) as u8),
                        1 => Atom::Lit(0, random.next(3) as u8),
                        2 => Atom::Seen { fetch: Fetch { map: 0, coord: 0, warped: false, channel: 0 }, tag: 1 },
                        _ => Atom::Gate { number: random.next(gates) as u32, tag: 1 },
                    })
                    .collect();
                (product, random.next(nodes) as Id)
            })
            .collect()
    }

    #[test]
    fn a_tape_gives_what_the_walk_gives() {
        let mut random = Random(11);
        let m = MaterialIr { stages: vec![StageIr { color_in: [15, 8, 12, 15], alpha_in: [7, 4, 6, 7], ..Default::default() }], pixel_stage_count: 1, ..Default::default() };
        let (mut taken, mut gated) = (0, 0);
        for round in 0..3000 {
            let mut split = art_split::split(&m).unwrap();
            let count = 2 + random.next(24);
            split.full = arena(&mut random, count);
            split.arena = arena(&mut random, count);
            split.art = [0; 4].map(|_| random.next(split.full.nodes.len()) as Id);
            split.lit = random.next(4) > 0;
            split.gates = Vec::new();
            for n in 0..3 {
                let side = |random: &mut Random| (0..1 + random.next(2)).map(|_| sum(random, count, n)).collect::<Vec<Sum>>();
                let (left, right) = (side(&mut random), side(&mut random));
                split.gates.push(art_split::Gate { equal: random.next(2) == 0, left, right });
            }
            split.glow = [0; 3].map(|_| sum(&mut random, count, 3));
            gated += usize::from(split.glow.iter().flat_map(|s| s.keys()).flatten().any(|a| matches!(a, Atom::Gate { .. })));
            let mut leaves = Leaves { maps: [[[0.0; 4]; 4]; 4], ramps: [[0.0; 4]; 4], rows: [[0.0; 4]; 4], vertex: [[0.0; 4]; 2] };
            leaves.ramps.iter_mut().chain(&mut leaves.rows).flatten().for_each(|v| *v = random.share());
            let tape = Tape::new(&split, &leaves);
            let (mut values, mut together) = (tape.values(), tape.values());
            // One point after another in the same values: nothing of the last stays.
            for _ in 0..2 {
                let points: [([[[f64; 4]; 4]; 4], [[f64; 4]; 2]); 8] = std::array::from_fn(|_| {
                    leaves.maps.iter_mut().flatten().chain(&mut leaves.vertex).flatten().for_each(|v| *v = random.share());
                    (leaves.maps, leaves.vertex)
                });
                let bits = |v: f64| if v.is_nan() { u64::MAX } else { v.to_bits() };
                let bits = |(held, open): ([f64; 4], [f64; 3])| (held.map(bits), open.map(bits));
                let side_by_side = tape.run(
                    &mut together,
                    |_, f| [0, 1, 2, 3].map(|c: usize| points.map(|p| p.0[f.map as usize][f.coord as usize][c])),
                    |n, c| points.map(|p| p.1[n][c]),
                );
                for (point, among) in points.into_iter().zip(side_by_side) {
                    (leaves.maps, leaves.vertex) = point;
                    let (mut held, mut open) = (split.art.map(|id| split.full.run(id, &leaves)), [0, 1, 2].map(|c: usize| split.full.run_open(split.art[c], &leaves)));
                    let less = split.taken(&leaves);
                    for c in 0..3 {
                        if less[c] != 0.0 {
                            taken += 1;
                            (held[c], open[c]) = ((held[c] + less[c]).max(0.0), (open[c] + less[c]).max(0.0));
                        }
                    }
                    let [alone] = tape.run(&mut values, |_, f| leaves.maps[f.map as usize][f.coord as usize].map(|v| [v]), |n, c| [leaves.vertex[n][c]]);
                    assert_eq!(bits((held, open)), bits(alone), "round {round}: {:?} {:?} {:?}", split.full.nodes, split.arena.nodes, split.glow);
                    assert_eq!(bits(alone), bits(among), "round {round}: side by side");
                }
            }
        }
        assert!(taken > 300 && gated > 300, "{taken} and {gated} say little");
    }
}
