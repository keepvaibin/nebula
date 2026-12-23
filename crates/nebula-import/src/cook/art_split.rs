//! The symbolic split of a material's colour stages into a surface and the light the Wii painted over it.
//!
//! A material's stages are run once with symbols in place of numbers. Every value is a sum of products: the factors
//! that are light or depend on it (`Atom`: a lit channel, a vertex colour, a map looked up by the view) stand apart,
//! and what multiplies them is a surface expression (`Node`: maps through the mesh's own coordinates, constants).
//! Sorting the products by their atoms separates
//!
//! - `base`: what the surface reflects, at full light, with no painted reflection in it;
//! - `glow`: what it shows with no light on it (a candidate for emission, decided by its row in materials.tsv);
//! - `art`: the surface's own colour at full light with every limit of the stages in it: what the cook measures,
//!   cleans and ships;
//! - `mirror`: the surface factor of each painted reflection (the gloss mask), the reflection itself removed;
//! - `opacity`: the alpha, with no view-dependent part.
//!
//! A map looked up by the normal, the reflection or a projection of the view has tag VIEW or SCREEN and is in none of
//! the four: nothing the enhanced and traced pictures read can reach it. Where the stages *mix* a painted reflection
//! over the art (`lerp(art, reflection, mask)`), the share it covered is given back to the art: the traced reflection
//! is added by Fresnel and needs no hole in the base.
//!
//! Most of the game's lit materials mix by the light: `lerp(shade colour, art, light)`, and a rim that goes as the light
//! comes, `lerp(rim, nothing, lit alpha)`. The end at no light is the Wii's ambient, painted into the program; the end at
//! full light is the surface. The split keeps the lit end times the light and drops the other (`Split::shade`).
//!
//! What cannot be split exactly (a view-dependent value inside a compare, or in an alpha the picture uses) is listed in
//! `review`, never dropped in silence: each such signature needs a row that says what was meant.
//!
//! Nothing here reads a model's, a material's or a texture's name.

use super::model_ir::{CoordIr, MaterialIr, NONE};
use std::collections::{BTreeMap, BTreeSet, HashMap};

/// What a value is made of, as bits.
pub const SURFACE: u8 = 1 << 0;
pub const VERTEX: u8 = 1 << 1;
pub const VIEW: u8 = 1 << 2;
pub const LIGHT: u8 = 1 << 3;
pub const SCREEN: u8 = 1 << 4;
pub const TIME: u8 = 1 << 5;

/// The most products a value may hold; the game's largest material makes under a hundred.
const MOST_PRODUCTS: usize = 2048;

/// The combiner's fixed constants, on the 0 to 1 scale.
const FRACTION: [f64; 8] = [1.0, 223.0 / 255.0, 191.0 / 255.0, 159.0 / 255.0, 128.0 / 255.0, 96.0 / 255.0, 64.0 / 255.0, 32.0 / 255.0];

/// A constant a material holds, which an animation or a mod can write: its kind, its number and its channel.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum Row {
    /// Registers 1 to 3 (0 to 2 here).
    Register(u8, u8),
    /// Constant colours 0 to 3.
    Constant(u8, u8),
    /// Channel 0 or 1's material colour.
    Material(u8, u8),
}

/// A map's fetch: the map, the coordinate it is read through, whether a second map bends that coordinate, the channel.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct Fetch {
    pub map: u8,
    pub coord: u8,
    pub warped: bool,
    pub channel: u8,
}

pub type Id = u32;

/// A surface expression, one channel. Equal expressions have one number (`Arena`).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Node {
    /// A number (its bits).
    Number(u64),
    Row(Row),
    Map(Fetch),
    /// A light ramp's lit end: the map's brightest texel's channel.
    RampTop(u8, u8),
    /// The vertex colour (`Split::art` only; in the sums it is an `Atom`).
    Vertex(u8, u8),
    Add(Id, Id),
    Mul(Id, Id),
    Clamp(Id),
    /// A register as a stage's operand: its low 8 bits, so a value below 0 or past 1 comes round (`Split::art` only).
    Wrap(Id),
    /// `a > b` on up to three channels, the last the most significant: (a, b) as `Pair` ids, then the value where true.
    Greater(Id, Id, Id),
    Equal(Id, Id, Id),
    /// A list of two or three channel values compared as one number (first the most significant).
    Key(Id, Id, Id),
}

/// A factor that is not the surface's.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum Atom {
    /// A colour channel's sum of lights and ambient (0 to 1): channel 0 or 1, component.
    Lit(u8, u8),
    /// The vertex colour.
    Vertex(u8, u8),
    /// A map read through a coordinate made of the normal, the reflection or the view; `tag` VIEW, SCREEN or LIGHT.
    Seen { fetch: Fetch, tag: u8 },
    /// A compare whose sides are not the surface's alone: its number in `Split::gates`.
    Gate { number: u32, tag: u8 },
}

impl Atom {
    pub fn tag(self) -> u8 {
        match self {
            Atom::Lit(..) => LIGHT,
            Atom::Vertex(..) => VERTEX,
            Atom::Seen { tag, .. } | Atom::Gate { tag, .. } => tag,
        }
    }
}

/// Atoms multiplied, in order, repeats kept (a square appears twice).
pub type Product = Vec<Atom>;
/// A sum of products: each with its surface factor.
pub type Sum = BTreeMap<Product, Id>;

fn tags_of(sum: &Sum) -> u8 {
    sum.keys().flatten().fold(0, |t, a| t | a.tag())
}

#[derive(Clone, Debug, Default)]
pub struct Arena {
    pub nodes: Vec<Node>,
    index: HashMap<Node, Id>,
}

impl Arena {
    pub fn put(&mut self, n: Node) -> Id {
        if let Some(&id) = self.index.get(&n) {
            return id;
        }
        let id = self.nodes.len() as Id;
        self.nodes.push(n);
        self.index.insert(n, id);
        id
    }
    pub fn number(&mut self, v: f64) -> Id {
        // One zero: -0.0 and 0.0 are the same number.
        self.put(Node::Number(if v == 0.0 { 0.0f64 } else { v }.to_bits()))
    }
    pub fn value(&self, id: Id) -> Option<f64> {
        match self.nodes[id as usize] {
            Node::Number(bits) => Some(f64::from_bits(bits)),
            _ => None,
        }
    }
    fn add(&mut self, a: Id, b: Id) -> Id {
        match (self.value(a), self.value(b)) {
            (Some(x), Some(y)) => self.number(x + y),
            (Some(0.0), _) => b,
            (_, Some(0.0)) => a,
            _ => {
                // x + -1 * x is nothing.
                if self.negative(b) == a || self.negative(a) == b {
                    return self.number(0.0);
                }
                self.put(Node::Add(a.min(b), a.max(b)))
            }
        }
    }
    fn negative(&mut self, a: Id) -> Id {
        let minus = self.number(-1.0);
        self.mul(minus, a)
    }
    fn mul(&mut self, a: Id, b: Id) -> Id {
        match (self.value(a), self.value(b)) {
            (Some(x), Some(y)) => self.number(x * y),
            (Some(0.0), _) => a,
            (_, Some(0.0)) => b,
            (Some(1.0), _) => b,
            (_, Some(1.0)) => a,
            // Numbers gather at the front: n * (m * x) is (n m) * x.
            (Some(x), _) => self.scale(x, b),
            (_, Some(y)) => self.scale(y, a),
            _ => {
                let ((x, p), (y, q)) = (self.factored(a), self.factored(b));
                if x != 1.0 || y != 1.0 {
                    let whole = self.mul(p, q);
                    return self.scale(x * y, whole);
                }
                self.put(Node::Mul(a.min(b), a.max(b)))
            }
        }
    }
    /// A product's leading number and the rest.
    fn factored(&self, a: Id) -> (f64, Id) {
        if let Node::Mul(x, y) = self.nodes[a as usize] {
            if let Some(v) = self.value(x) {
                return (v, y);
            }
            if let Some(v) = self.value(y) {
                return (v, x);
            }
        }
        (1.0, a)
    }
    fn scale(&mut self, by: f64, a: Id) -> Id {
        let (own, rest) = self.factored(a);
        let v = by * own;
        if v == 1.0 {
            return rest;
        }
        let n = self.number(v);
        if v == 0.0 {
            return n;
        }
        self.put(Node::Mul(n.min(rest), n.max(rest)))
    }
    fn clamp(&mut self, a: Id) -> Id {
        match self.nodes[a as usize] {
            Node::Number(bits) => self.number(f64::from_bits(bits).clamp(0.0, 1.0)),
            Node::Clamp(_) | Node::Map(_) | Node::RampTop(..) | Node::Vertex(..) | Node::Wrap(_) => a,
            _ => self.put(Node::Clamp(a)),
        }
    }
    /// A register's value as a stage's operand. What is between 0 and 1 already stays as it is.
    fn wrap(&mut self, a: Id) -> Id {
        match self.nodes[a as usize] {
            Node::Number(bits) => self.number(wrapped(f64::from_bits(bits))),
            Node::Row(Row::Constant(..) | Row::Material(..)) => a,
            Node::Clamp(_) | Node::Map(_) | Node::RampTop(..) | Node::Vertex(..) | Node::Wrap(_) => a,
            _ => self.put(Node::Wrap(a)),
        }
    }
    fn lerp(&mut self, a: Id, b: Id, c: Id) -> Id {
        let minus = self.negative(a);
        let span = self.add(b, minus);
        let part = self.mul(span, c);
        self.add(a, part)
    }
    /// The maps an expression reads.
    pub fn maps(&self, id: Id, out: &mut BTreeSet<Fetch>) {
        self.walk(id, &mut |n| {
            if let Node::Map(f) = n {
                out.insert(*f);
            }
        });
    }
    /// Every node under `id`, each once.
    pub fn walk(&self, id: Id, visit: &mut dyn FnMut(&Node)) {
        let mut seen = BTreeSet::new();
        let mut stack = vec![id];
        while let Some(id) = stack.pop() {
            if !seen.insert(id) {
                continue;
            }
            let node = &self.nodes[id as usize];
            visit(node);
            match *node {
                Node::Add(a, b) | Node::Mul(a, b) => stack.extend([a, b]),
                Node::Clamp(a) | Node::Wrap(a) => stack.push(a),
                Node::Greater(a, b, c) | Node::Equal(a, b, c) | Node::Key(a, b, c) => stack.extend([a, b, c]),
                Node::Number(_) | Node::Row(_) | Node::Map(_) | Node::RampTop(..) | Node::Vertex(..) => {}
            }
        }
    }
    /// The expression's value: `map` and `ramp` give a map's sample, `row` a constant's.
    pub fn run(&self, id: Id, inputs: &dyn Inputs) -> f64 {
        let key = |id: Id| -> [f64; 3] {
            match self.nodes[id as usize] {
                Node::Key(a, b, c) => [self.run(a, inputs), self.run(b, inputs), self.run(c, inputs)],
                _ => [self.run(id, inputs), 0.0, 0.0],
            }
        };
        match self.nodes[id as usize] {
            Node::Number(bits) => f64::from_bits(bits),
            Node::Row(r) => inputs.row(r),
            Node::Map(f) => inputs.map(f),
            Node::RampTop(m, c) => inputs.ramp_top(m, c),
            Node::Vertex(n, c) => inputs.atom(Atom::Vertex(n, c)),
            Node::Add(a, b) => self.run(a, inputs) + self.run(b, inputs),
            Node::Mul(a, b) => self.run(a, inputs) * self.run(b, inputs),
            Node::Clamp(a) => self.run(a, inputs).clamp(0.0, 1.0),
            Node::Wrap(a) => wrapped(self.run(a, inputs)),
            Node::Greater(a, b, v) => if key(a) > key(b) { self.run(v, inputs) } else { 0.0 },
            Node::Equal(a, b, v) => if key(a) == key(b) { self.run(v, inputs) } else { 0.0 },
            Node::Key(a, ..) => self.run(a, inputs),
        }
    }

    /// `run` with the top of the last clamp open: what the stages give before the screen's limit. Opened where that only
    /// carries the value on (a clamp, a clamped value as an operand, a product of two that are not below 0); in a sum a
    /// clamped value can stand on both sides of a mix, so a sum takes its own as they are.
    pub fn run_open(&self, id: Id, inputs: &dyn Inputs) -> f64 {
        match self.nodes[id as usize] {
            Node::Clamp(a) => self.run_open(a, inputs).max(0.0),
            Node::Wrap(a) if matches!(self.nodes[a as usize], Node::Clamp(_)) => self.run_open(a, inputs),
            Node::Mul(a, b) if self.run(a, inputs) >= 0.0 && self.run(b, inputs) >= 0.0 => self.run_open(a, inputs) * self.run_open(b, inputs),
            _ => self.run(id, inputs),
        }
    }
}

/// A colour with the brightness of `held` (its strongest channel) and, where the console's clamp washed it out, the hue of
/// `open`, the same colour before the clamp. The clamp stops a channel at a time: most programs of the game double the
/// art, red reaches 1 first and green and blue catch up, so a skin painted bright came out even white, and gold silver.
/// On the console the light is under full and the player sees the hue; a surface's own colour has to keep it. A colour the
/// clamp leaves saturated is not washed out: it is the yellow the game shows, and its hue before the clamp is an orange it
/// never does.
pub fn hue_kept(held: [f64; 3], open: [f64; 3]) -> [f64; 3] {
    let strongest = |c: [f64; 3]| c[0].max(c[1]).max(c[2]);
    let (to, from) = (strongest(held), strongest(open));
    if from <= 1.0 || to <= 0.0 {
        return held;
    }
    let saturation = 1.0 - held[0].min(held[1]).min(held[2]) / to;
    let seen = ((saturation - WASHED) / (PURE - WASHED)).clamp(0.0, 1.0);
    std::array::from_fn(|c| {
        let painted = open[c] * to / from;
        painted + (held[c] - painted) * seen
    })
}

/// A clamped colour under the one saturation has the hue it was painted, over the other the hue the clamp left, and
/// between them part of each.
const WASHED: f64 = 0.6;
const PURE: f64 = 0.9;

fn wrapped(v: f64) -> f64 {
    v - (v * 255.0 / 256.0).floor() * 256.0 / 255.0
}

/// What an expression's leaves are worth.
pub trait Inputs {
    fn map(&self, fetch: Fetch) -> f64;
    fn ramp_top(&self, map: u8, channel: u8) -> f64;
    fn row(&self, row: Row) -> f64;
    fn atom(&self, atom: Atom) -> f64;
}

/// The inputs with every picture black: what is left of an expression is its registers' and constants'.
struct NoPicture<'a>(&'a dyn Inputs);

impl Inputs for NoPicture<'_> {
    fn map(&self, _: Fetch) -> f64 {
        0.0
    }
    fn ramp_top(&self, _: u8, _: u8) -> f64 {
        0.0
    }
    fn row(&self, row: Row) -> f64 {
        self.0.row(row)
    }
    fn atom(&self, atom: Atom) -> f64 {
        self.0.atom(atom)
    }
}

/// Why a material cannot be split without a row that says what its artist meant.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum Review {
    /// A value that depends on the view is one side of a compare.
    ViewInCompare,
    /// The picture's alpha (its blend or its alpha test) depends on the view.
    ViewInAlpha,
    /// The material shows a view-dependent map and nothing of its own: no base, no glow, no surface factor.
    OnlyView,
    /// The frame itself is one of its maps: what it shows is behind it.
    ReadsScreen,
    /// The material shows its art only where the light is absent: its lit end is empty.
    ArtInShade,
}

impl Review {
    pub fn text(self) -> &'static str {
        match self {
            Review::ViewInCompare => "a view-dependent value in a compare",
            Review::ViewInAlpha => "a view-dependent alpha",
            Review::OnlyView => "nothing but a painted reflection",
            Review::ReadsScreen => "reads the frame",
            Review::ArtInShade => "art only where the light is absent",
        }
    }
}

/// How the picture takes the material.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum Cover {
    Opaque,
    Cutout,
    Blend,
    Add,
    /// Darkens or inverts what is behind it.
    Modulate,
}

impl Cover {
    pub fn name(self) -> &'static str {
        match self {
            Cover::Opaque => "opaque",
            Cover::Cutout => "cutout",
            Cover::Blend => "blend",
            Cover::Add => "add",
            Cover::Modulate => "modulate",
        }
    }
    pub fn of(m: &MaterialIr) -> Cover {
        match (m.blend_type, m.blend_src, m.blend_dst) {
            (0, ..) | (1, 1, 0) => {
                if alpha_tested(m) {
                    Cover::Cutout
                } else {
                    Cover::Opaque
                }
            }
            (1, _, 1) => Cover::Add,
            (1, 0 | 2 | 3 | 8 | 9, _) | (1, _, 2 | 3 | 8 | 9) | (2, ..) => Cover::Modulate,
            _ => Cover::Blend,
        }
    }
    /// Whether the picture uses the material's alpha.
    pub fn reads_alpha(self) -> bool {
        !matches!(self, Cover::Opaque)
    }
}

fn alpha_tested(m: &MaterialIr) -> bool {
    let (a, op, b) = (m.alpha_comp0, m.alpha_op, m.alpha_comp1);
    !(a == 7 && b == 7) && !(op == 1 && (a == 7 || b == 7))
}

/// A material, split.
#[derive(Clone, Debug)]
pub struct Split {
    pub arena: Arena,
    /// The stages' colour and alpha as they are, light and reflections in it (r, g, b, a): what the split is checked by.
    pub whole: [Sum; 4],
    /// What the surface reflects at full light: vertex colour atoms only.
    pub base: [Sum; 3],
    /// What it shows with no light: vertex colour atoms only. Empty for a material that is not lit: `base` holds all of
    /// it, and its row says whether that is albedo or emission.
    pub glow: [Sum; 3],
    /// The surface's own colour and alpha: the stages run at full light with the painted reflections out, and with the
    /// Wii's own limits (each stage's clamp, an operand's 8 bits). Half the lit materials add the light to the art or
    /// take a shade from it (`art + light - shade`, clamped), so neither `base` nor `glow` is the colour alone, and
    /// their sum is not where a stage clamps. Its substance says what it is: what the surface reflects, or what it
    /// gives. No atom is in it but the vertex colour (`Node::Vertex`).
    pub art: [Id; 4],
    /// Where `art`'s numbers stand: apart from `arena`, so that a signature hangs on the sums alone.
    pub full: Arena,
    /// Every look-up by the view: none of them may be in `art`.
    pub seen: BTreeSet<Fetch>,
    /// The surface factor of its painted reflections (r, g, b): the gloss mask and its tint. None: it has none.
    pub mirror: Option<[Id; 3]>,
    pub opacity: Sum,
    pub cover: Cover,
    /// Whether any light reaches the colour.
    pub lit: bool,
    /// Whether a painted reflection was mixed over the art and not added or multiplied.
    pub mixed: bool,
    /// Whether the stages mixed by the light toward a shade colour, which is left out.
    pub shade: bool,
    /// Whether `art` holds a painted reflection where a picture lays it over a plain colour, read as `split_under` was
    /// given (1 by `split`): there the picture is the art, and the reflection's level how bright.
    pub under_read: bool,
    /// Whether a painted reflection leads from one plain colour to another (`Keeps::Ramp`); `art` has the first
    /// (`at_level` says when a paint has not).
    pub ramp: bool,
    /// Whether a stage takes a half off a colour that holds a painted reflection: the reflection gives it back, and `art`,
    /// without the one and with the other, is darker than the paint (`at_level`).
    pub sunk: bool,
    /// Every tag the colour (and, where used, the alpha) holds.
    pub tags: u8,
    /// The maps read by the view (removed), and those of the surface (kept).
    pub view_maps: BTreeSet<u8>,
    pub surface_maps: BTreeSet<Fetch>,
    pub review: BTreeSet<Review>,
    /// The values the stages clamp and the register operands they wrap: where each stays in 0 to 1 the sums are exact.
    pub bounded: Vec<Sum>,
    pub gates: Vec<Gate>,
}

/// A compare with light or a view in it.
#[derive(Clone, Debug)]
pub struct Gate {
    pub equal: bool,
    /// Most significant first.
    pub left: Vec<Sum>,
    pub right: Vec<Sum>,
}

/// A register channel: its exact value and the value with no view-dependent part.
#[derive(Clone, Default)]
struct Value {
    whole: Sum,
    kept: Sum,
    /// The value at full light with no view-dependent part, limits and all (in `full`, whose node 0 is the number 0).
    art: Id,
}

struct Splitter<'a> {
    m: &'a MaterialIr,
    arena: Arena,
    full: Arena,
    bounded: Vec<Sum>,
    gates: Vec<Gate>,
    review: BTreeSet<Review>,
    mixed: bool,
    shade: bool,
    seen: BTreeSet<Fetch>,
    /// What a painted reflection is read as in `art` where a picture lays it over a plain colour (Keeps::MixToOne).
    under: f64,
    under_read: bool,
    /// Whether a ramp is read at `under` too, and not at its first colour; and whether there is one.
    climb: bool,
    ramp: bool,
    /// Whether `art` reads every painted reflection at `under`, and not as none.
    raised: bool,
    sunk: bool,
}

/// What a stage's mix keeps of its two sides once the painted reflection is out.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Keeps {
    First,
    Second,
    Mix,
    /// `lerp(a, 1, c)`: a reflection laid over a plain colour by a picture, the reflection taken as white.
    MixToOne,
    /// `lerp(a, b, c)`, both sides plain colours and `c` a painted reflection alone: a ramp from one colour to the other
    /// that is the surface's whole look (a warp pipe, from its near black to its bright green).
    Ramp,
}

/// The texture matrix modes that project from the camera (view projection, with and without the effect matrix).
fn view_projected(mode: u8) -> bool {
    matches!(mode, 3 | 9)
}

/// What a coordinate is made of: SURFACE (the mesh's own), VIEW (the normal or the reflection), SCREEN (the view's
/// projection), LIGHT or VERTEX (a colour channel used as a coordinate).
pub fn coordinate_tag(m: &MaterialIr, c: &CoordIr) -> u8 {
    if c.kind == 10 || c.source >= 32 {
        // A toon ramp: the lit colour is its coordinate. An unlit channel's is the vertex's or a constant.
        let channel = if c.source == 33 { 2 } else { 0 };
        if channel as u32 >= 2 * m.channel_count {
            return VERTEX;
        }
        let ch = &m.channels[channel];
        return if ch.enable != 0 {
            LIGHT
        } else if ch.material_source != 0 {
            VERTEX
        } else {
            SURFACE
        };
    }
    match c.source {
        // The normal, the tangent and the binormal: any matrix makes a picture that turns with the view or the pose.
        1..=3 => VIEW,
        0 => {
            let mode = if c.matrix == NONE {
                0
            } else {
                m.matrices.iter().find(|x| u32::from(x.slot) == c.matrix).map_or(0, |x| x.info & 0x3F)
            };
            if view_projected(mode) {
                SCREEN
            } else {
                // Object or world position: a pattern that stands on the surface or in the world, not in the view.
                SURFACE
            }
        }
        _ => SURFACE,
    }
}

impl Splitter<'_> {
    fn surface(&mut self, id: Id) -> Sum {
        if self.arena.value(id) == Some(0.0) {
            return Sum::new();
        }
        Sum::from([(Product::new(), id)])
    }
    fn number(&mut self, v: f64) -> Value {
        let id = self.arena.number(v);
        let sum = self.surface(id);
        Value { whole: sum.clone(), kept: sum, art: self.full.number(v) }
    }
    fn plain(&mut self, node: Node) -> Value {
        let id = self.arena.put(node);
        let sum = self.surface(id);
        Value { whole: sum.clone(), kept: sum, art: self.full.put(node) }
    }
    fn atom(&mut self, atom: Atom) -> Value {
        let one = self.arena.number(1.0);
        let whole = Sum::from([(vec![atom], one)]);
        let kept = if atom.tag() & (VIEW | SCREEN) != 0 { Sum::new() } else { whole.clone() };
        let art = match atom {
            Atom::Lit(..) => self.full.number(1.0),
            Atom::Vertex(n, c) => self.full.put(Node::Vertex(n, c)),
            Atom::Seen { fetch, tag } if tag & (VIEW | SCREEN) == 0 => self.full.put(Node::RampTop(fetch.map, fetch.channel)),
            Atom::Seen { tag, .. } if self.raised && tag & VIEW != 0 => self.full.number(self.under),
            Atom::Seen { .. } | Atom::Gate { .. } => 0,
        };
        Value { whole, kept, art }
    }
    fn add(&mut self, a: &Sum, b: &Sum) -> Sum {
        let mut out = a.clone();
        for (product, &factor) in b {
            let sum = match out.get(product) {
                Some(&own) => self.arena.add(own, factor),
                None => factor,
            };
            if self.arena.value(sum) == Some(0.0) {
                out.remove(product);
            } else {
                out.insert(product.clone(), sum);
            }
        }
        out
    }
    fn mul(&mut self, a: &Sum, b: &Sum) -> Result<Sum, String> {
        let mut out = Sum::new();
        for (pa, &fa) in a {
            for (pb, &fb) in b {
                let mut product: Product = pa.iter().chain(pb).copied().collect();
                product.sort_unstable();
                let factor = self.arena.mul(fa, fb);
                let one = Sum::from([(product, factor)]);
                out = self.add(&out, &one);
            }
            if out.len() > MOST_PRODUCTS {
                return Err(format!("a colour of more than {MOST_PRODUCTS} products"));
            }
        }
        Ok(out)
    }
    fn scaled(&mut self, a: &Sum, by: f64) -> Sum {
        if by == 1.0 {
            return a.clone();
        }
        let n = self.arena.number(by);
        a.iter().map(|(p, &f)| (p.clone(), f)).collect::<Vec<_>>().into_iter().map(|(p, f)| (p, self.arena.mul(n, f))).collect()
    }
    /// a + (b - a) c
    fn lerp(&mut self, a: &Sum, b: &Sum, c: &Sum) -> Result<Sum, String> {
        if a == b || c.is_empty() {
            return Ok(a.clone());
        }
        let minus = self.scaled(a, -1.0);
        let span = self.add(b, &minus);
        let part = self.mul(&span, c)?;
        Ok(self.add(a, &part))
    }
    /// The mix with no view-dependent part. Where one side is a painted reflection alone and the other is the art, the
    /// art is whole: the mask says where the reflection lay, not where the art is missing. But where the other side has no
    /// picture and the mask is one, the mask is the art (a floor's tiles, a plate's scratches): it stays, over the plain
    /// side or toward white as the stage laid it.
    fn kept_lerp(&mut self, a: &Value, b: &Value, c: &Value) -> Result<(Sum, Keeps), String> {
        let only_seen = |v: &Value| v.kept.is_empty() && !v.whole.is_empty();
        if c.whole.is_empty() {
            return Ok((a.kept.clone(), Keeps::First));
        }
        // Mixed by the light: the lit end is the surface, the other the Wii's shade colour or its rim.
        if tags_of(&c.kept) & LIGHT != 0 && !c.kept.is_empty() && tags_of(&a.kept) & LIGHT == 0 && !a.whole.is_empty() {
            if b.kept.is_empty() && self.has_map(&a.kept) {
                // Nothing at full light but art at none: kept, and listed.
                self.review.insert(Review::ArtInShade);
                return Ok((a.kept.clone(), Keeps::First));
            }
            self.shade = true;
            return Ok((self.mul(&b.kept, &c.kept)?, Keeps::Mix));
        }
        // lerp(reflection, art, vertex or surface mask), and its mirror image.
        if only_seen(b) && !a.kept.is_empty() {
            self.mixed = true;
            if self.has_map(&a.kept) || !self.has_map(&c.kept) {
                return Ok((a.kept.clone(), Keeps::First));
            }
            let one = self.arena.number(1.0);
            let white = self.surface(one);
            // A side that is white itself has the picture in what the reflection leaves of it: the plain mix below.
            if a.kept != white {
                return Ok((self.lerp(&a.kept, &white, &c.kept)?, Keeps::MixToOne));
            }
        }
        if only_seen(a) && !b.kept.is_empty() {
            self.mixed = true;
            if self.has_map(&b.kept) || !self.has_map(&c.kept) {
                return Ok((b.kept.clone(), Keeps::Second));
            }
        }
        let plain = |s: &Self, v: &Value| !v.kept.is_empty() && !s.has_map(&v.kept);
        let ramp = only_seen(c) && tags_of(&c.whole) & VIEW != 0 && a.kept != b.kept && plain(self, a) && plain(self, b);
        Ok((self.lerp(&a.kept, &b.kept, &c.kept)?, if ramp { Keeps::Ramp } else { Keeps::Mix }))
    }
    fn has_map(&self, sum: &Sum) -> bool {
        let mut maps = BTreeSet::new();
        for &f in sum.values() {
            self.arena.maps(f, &mut maps);
        }
        !maps.is_empty()
    }
    /// The stage's clamp: exact on a surface value; a value with light in it is taken whole (its bound is checked by
    /// `bounded` where the split is tested), because the clamp is the Wii's display limit and not the surface's.
    fn clamped(&mut self, v: Value) -> Value {
        self.bounded.push(v.whole.clone());
        let mut one = |sum: Sum| -> Sum {
            match sum.len() {
                1 if sum.keys().next().is_some_and(Vec::is_empty) => {
                    let id = *sum.values().next().unwrap_or(&0);
                    let id = self.arena.clamp(id);
                    if self.arena.value(id) == Some(0.0) { Sum::new() } else { Sum::from([(Product::new(), id)]) }
                }
                _ => sum,
            }
        };
        Value { whole: one(v.whole), kept: one(v.kept), art: self.full.clamp(v.art) }
    }
    fn combine(&mut self, inputs: [&Value; 4], op: u8, bias: u8, scale: u8, clamp: u8) -> Result<Value, String> {
        let [a, b, c, d] = inputs;
        let whole = self.lerp(&a.whole, &b.whole, &c.whole)?;
        let (kept, keeps) = self.kept_lerp(a, b, c)?;
        let mut art = match keeps {
            Keeps::First => a.art,
            Keeps::Second => b.art,
            Keeps::Mix => self.full.lerp(a.art, b.art, c.art),
            Keeps::MixToOne => {
                self.under_read = true;
                let under = self.full.number(self.under);
                self.full.lerp(a.art, under, c.art)
            }
            Keeps::Ramp => {
                self.ramp = true;
                if self.climb {
                    let at = self.full.number(self.under);
                    self.full.lerp(a.art, b.art, at)
                } else {
                    a.art
                }
            }
        };
        let sign = if op == 1 { -1.0 } else { 1.0 };
        self.sunk |= bias % 3 == 2 && inputs.iter().any(|v| tags_of(&v.whole) & VIEW != 0);
        let offset = match bias % 3 {
            1 => 128.0 / 255.0,
            2 => -128.0 / 255.0,
            _ => 0.0,
        };
        let by = [1.0, 2.0, 4.0, 0.5][scale as usize & 3];
        let numbers = [sign, offset, by].map(|v| self.full.number(v));
        art = self.full.mul(numbers[0], art);
        art = self.full.add(d.art, art);
        art = self.full.add(numbers[1], art);
        art = self.full.mul(numbers[2], art);
        let mut finish = |mix: Sum, d: &Sum| {
            let mix = self.scaled(&mix, sign);
            let mut v = self.add(d, &mix);
            if offset != 0.0 {
                let id = self.arena.number(offset);
                v = self.add(&v, &Sum::from([(Product::new(), id)]));
            }
            self.scaled(&v, by)
        };
        let v = Value { whole: finish(whole, &d.whole), kept: finish(kept, &d.kept), art };
        Ok(if clamp != 0 { self.clamped(v) } else { v })
    }
    /// `(a compare b) ? c : 0`, the sides given most significant channel first.
    fn gate(&mut self, equal: bool, left: &[&Value], right: &[&Value], c: &Value) -> Result<Value, String> {
        let pure = |v: &Sum| v.keys().all(Vec::is_empty);
        let tag = left.iter().chain(right).fold(0, |t, v| t | tags_of(&v.whole));
        if tag & (VIEW | SCREEN) != 0 {
            self.review.insert(Review::ViewInCompare);
        }
        let mut one = |left: Vec<Sum>, right: Vec<Sum>, c: &Sum| -> Result<Sum, String> {
            if left.iter().chain(&right).all(&pure) {
                let mut key = |sums: &[Sum]| {
                    let mut ids = [self.arena.number(0.0); 3];
                    for (id, sum) in ids.iter_mut().zip(sums) {
                        if let Some(&f) = sum.values().next() {
                            *id = f;
                        }
                    }
                    self.arena.put(Node::Key(ids[0], ids[1], ids[2]))
                };
                let (l, r) = (key(&left), key(&right));
                return Ok(c
                    .iter()
                    .map(|(p, &f)| (p.clone(), self.arena.put(if equal { Node::Equal(l, r, f) } else { Node::Greater(l, r, f) })))
                    .collect());
            }
            let tag = left.iter().chain(&right).fold(0, |t, s| t | tags_of(s));
            let number = self.gates.len() as u32;
            self.gates.push(Gate { equal, left, right });
            let unit = self.arena.number(1.0);
            self.mul(&Sum::from([(vec![Atom::Gate { number, tag }], unit)]), c)
        };
        let whole = one(left.iter().map(|v| v.whole.clone()).collect(), right.iter().map(|v| v.whole.clone()).collect(), &c.whole)?;
        let kept = one(left.iter().map(|v| v.kept.clone()).collect(), right.iter().map(|v| v.kept.clone()).collect(), &c.kept)?;
        let key = |sides: &[&Value]| {
            let at = |k: usize| sides.get(k).map_or(0, |v| v.art);
            Node::Key(at(0), at(1), at(2))
        };
        let (l, r) = (self.full.put(key(left)), self.full.put(key(right)));
        let art = if c.art == 0 { 0 } else { self.full.put(if equal { Node::Equal(l, r, c.art) } else { Node::Greater(l, r, c.art) }) };
        Ok(Value { whole, kept, art })
    }
    /// Colour channel `number` as a stage reads it (its order's code), component `c`.
    fn raster(&mut self, code: u8, c: u8) -> Result<Value, String> {
        let channel = match code {
            4 => 0u8,
            5 => 1,
            0 | 1 => return Err(format!("a stage reads colour channel {code} alone")),
            _ => return Ok(Value::default()),
        };
        if u32::from(channel) >= self.m.channel_count {
            return Ok(self.atom(Atom::Vertex(channel, c)));
        }
        let ch = self.m.channels[2 * channel as usize + usize::from(c == 3)];
        let colour = if ch.material_source != 0 {
            self.atom(Atom::Vertex(channel, c))
        } else {
            self.plain(Node::Row(Row::Material(channel, c)))
        };
        if ch.enable == 0 {
            return Ok(colour);
        }
        let light = self.atom(Atom::Lit(channel, c));
        Ok(Value { whole: self.mul(&colour.whole, &light.whole)?, kept: self.mul(&colour.kept, &light.kept)?, art: colour.art })
    }
    fn fetch(&mut self, stage: &super::model_ir::StageIr, channel: u8) -> Value {
        let m = self.m;
        let warped = !m.warp_orders.is_empty() && stage.warp.iter().any(|&b| b != 0);
        let fetch = Fetch { map: stage.map, coord: stage.coord, warped, channel };
        let mut tag = m.coords.get(stage.coord as usize).map_or(SURFACE, |c| coordinate_tag(m, c));
        if warped {
            // The map that bends the coordinate, read by the view, makes the bent one the view's too.
            if let Some(order) = m.warp_orders.get(stage.warp[0] as usize) {
                let other = m.coords.get(order[0] as usize).map_or(SURFACE, |c| coordinate_tag(m, c));
                if other & (VIEW | SCREEN) != 0 {
                    tag = other;
                }
            }
        }
        if tag == SURFACE {
            self.plain(Node::Map(fetch))
        } else if tag == VERTEX {
            // A map indexed by a vertex colour: a gradient painted on the mesh. Its value is the surface's.
            self.plain(Node::Map(fetch))
        } else {
            if tag & (VIEW | SCREEN) != 0 {
                self.seen.insert(fetch);
            }
            self.atom(Atom::Seen { fetch, tag })
        }
    }
}

/// Whether a map read by the place is only added to the colour before it: light painted by height or depth, as the heat over Melty
/// Molten's lava on the domes and steps that stand in it. It is no colour of the thing, as a painted reflection is none: the lava's own
/// light is there. A map read by the place that is the colour, or that the colour is multiplied by, is a pattern and stays.
pub fn is_light_by_the_place(m: &MaterialIr, map: u8, coord: u8) -> bool {
    const TEXEL: u8 = 8;
    const ZERO: u8 = 15;
    let constant = |x: u8| matches!(x, 2 | 4 | 6 | 12 | 13 | 14);
    let mut reads = m.stages[..(m.pixel_stage_count as usize).min(m.stages.len())].iter().filter(|s| s.map == map && s.coord == coord && s.color_in.contains(&TEXEL)).peekable();
    m.coords.get(usize::from(coord)).is_some_and(|c| c.source == 0)
        && reads.peek().is_some()
        && reads.all(|stage| {
            let [a, b, c, d] = stage.color_in;
            let laid_over = d == 0 && a == ZERO && (b == TEXEL && constant(c) || c == TEXEL && constant(b));
            let under_it = d == TEXEL && [a, b, c].iter().any(|&x| x != ZERO) && ![a, b, c].contains(&TEXEL);
            (laid_over || under_it) && stage.color_op == 0
        })
}

fn constant_row(sel: u8, channel: u8) -> Result<Option<Row>, String> {
    Ok(match sel {
        0..=7 => None,
        0x0C..=0x0F if channel < 3 => Some(Row::Constant(sel - 0x0C, channel)),
        0x10..=0x1F => Some(Row::Constant((sel - 0x10) % 4, (sel - 0x10) / 4)),
        _ => return Err(format!("constant selection {sel}")),
    })
}

/// The material's stages split.
pub fn split(m: &MaterialIr) -> Result<Split, String> {
    split_under(m, 1.0)
}

/// `split` with the painted reflection a picture lays over a plain colour read in `art` as `under` (0 to 1), not as white.
/// A metal's art is its reflectance, all the reflection there is: white. A paint's is its colour under a reflection the
/// tracer draws itself, and the stage shows it at the reflection's own level: white there doubles and clips a navy or a
/// brown plate to white, where the game shows it dark (Battlerock's dark metal, a saucer's brown hull). The sums, and so
/// the signature, are the same whatever `under` is.
pub fn split_under(m: &MaterialIr, under: f64) -> Result<Split, String> {
    split_with(m, under, false, false)
}

/// How much of a ramp's brightness at its reflection's level the first colour must have to be the paint's own.
const RAMP_DARK: f64 = 0.5;

/// A paint's split `x` read again with its painted reflections at `level`. A ramp's first colour is the paint's own under
/// a sheen (an orange plate that pales toward its edge), but where it is under half as bright as the ramp is at that
/// level it is the ramp's dark end, a shade the artists painted and no colour of the thing (a warp pipe's near black):
/// then the paint has the colour at the level. rt_records.cpp rt_record_program does the same to a colour the game sets.
/// A paint whose stages take a half off for what its reflections add (Bowser's Star Reactor's green tube: its corners'
/// colour, two reflections, and a half less) is read with them at the level: without the ones and with the other it was
/// near black, and the tracer's own mirror over it grey.
pub fn at_level(m: &MaterialIr, x: Split, level: f64) -> Split {
    let bright = |s: &Split| {
        let inputs = Numbers { m, maps: &|_| [1.0; 4], lit: &|_, _| 1.0, vertex: &|_, _| 1.0 };
        (0..3).map(|c: usize| s.full.run(s.art[c], &inputs).max(0.0)).sum::<f64>()
    };
    if x.sunk {
        if let Ok(raised) = split_with(m, level, true, true) {
            return raised;
        }
    }
    let again = split_under(m, level).unwrap_or(x);
    if again.ramp {
        if let Ok(climbed) = split_with(m, level, true, false) {
            if bright(&again) < RAMP_DARK * bright(&climbed) {
                return climbed;
            }
        }
    }
    again
}

fn split_with(m: &MaterialIr, under: f64, climb: bool, raised: bool) -> Result<Split, String> {
    let mut s = Splitter {
        m,
        arena: Arena::default(),
        full: Arena::default(),
        bounded: Vec::new(),
        gates: Vec::new(),
        review: BTreeSet::new(),
        mixed: false,
        shade: false,
        seen: BTreeSet::new(),
        under,
        under_read: false,
        climb,
        ramp: false,
        raised,
        sunk: false,
    };
    // Node 0, the empty value's.
    s.full.number(0.0);
    let mut registers: Vec<[Value; 4]> = Vec::with_capacity(4);
    let one = s.number(1.0);
    registers.push([one.clone(), one.clone(), one.clone(), one.clone()]);
    for r in 0..3u8 {
        registers.push([0, 1, 2, 3].map(|c| s.plain(Node::Row(Row::Register(r, c)))));
    }
    let count = (m.pixel_stage_count as usize).min(m.stages.len());
    for stage in &m.stages[..count] {
        let texture = if stage.map != 0xFF {
            let table = m.swaps[stage.texture_swap as usize & 3];
            [0, 1, 2, 3].map(|c: usize| s.fetch(stage, table[c] & 3))
        } else {
            Default::default()
        };
        let table = m.swaps[stage.raster_swap as usize & 3];
        let reads_raster = stage.color_in.iter().any(|&x| x == 10 || x == 11) || stage.alpha_in.contains(&5);
        let mut raster: [Value; 4] = Default::default();
        if reads_raster {
            for c in 0..4 {
                raster[c] = s.raster(stage.channel, table[c] & 3)?;
            }
        }
        let mut constant: [Value; 4] = Default::default();
        for c in 0..4u8 {
            let used = if c < 3 { stage.color_in.contains(&14) } else { stage.alpha_in.contains(&6) };
            if used {
                let sel = if c < 3 { stage.color_constant } else { stage.alpha_constant };
                constant[c as usize] = match constant_row(sel, c)? {
                    Some(row) => s.plain(Node::Row(row)),
                    None => s.number(FRACTION[sel as usize & 7]),
                };
            }
        }
        let half = s.number(128.0 / 255.0);
        let colour = |sel: u8, c: usize| -> Value {
            match sel & 15 {
                r @ (0 | 2 | 4 | 6) => registers[r as usize / 2][c].clone(),
                r @ (1 | 3 | 5 | 7) => registers[r as usize / 2][3].clone(),
                8 => texture[c].clone(),
                9 => texture[3].clone(),
                10 => raster[c].clone(),
                11 => raster[3].clone(),
                12 => one.clone(),
                13 => half.clone(),
                14 => constant[c].clone(),
                _ => Value::default(),
            }
        };
        let alpha = |sel: u8| -> Value {
            match sel & 7 {
                r @ 0..=3 => registers[r as usize][3].clone(),
                4 => texture[3].clone(),
                5 => raster[3].clone(),
                6 => constant[3].clone(),
                _ => Value::default(),
            }
        };
        // A register read as an operand wraps past 8 bits; the sums take it whole, and the test of the split sees where
        // one would have wrapped. `art` wraps it.
        for &sel in &stage.color_in[..3] {
            if sel < 8 {
                for c in 0..3 {
                    s.bounded.push(colour(sel, c).whole);
                }
            }
        }
        for &sel in &stage.alpha_in[..3] {
            if sel < 4 {
                s.bounded.push(alpha(sel).whole);
            }
        }
        let mut made: [Value; 4] = Default::default();
        if stage.color_op <= 1 {
            for (c, made) in made[..3].iter_mut().enumerate() {
                let mut v = [0, 1, 2, 3].map(|k: usize| colour(stage.color_in[k], c));
                v[..3].iter_mut().for_each(|v| v.art = s.full.wrap(v.art));
                *made = s.combine([&v[0], &v[1], &v[2], &v[3]], stage.color_op, stage.color_bias, stage.color_scale, stage.color_clamp)?;
            }
        } else {
            let equal = stage.color_op % 2 == 1;
            let together: Option<&[usize]> = match stage.color_op & !1 {
                8 => Some(&[0]),
                10 => Some(&[1, 0]),
                12 => Some(&[2, 1, 0]),
                14 => None,
                n => return Err(format!("colour op {n}")),
            };
            for (c, made) in made[..3].iter_mut().enumerate() {
                let side = |k: usize| -> Vec<Value> {
                    match together {
                        Some(order) => order.iter().map(|&i| colour(stage.color_in[k], i)).collect(),
                        None => vec![colour(stage.color_in[k], c)],
                    }
                };
                let (mut left, mut right, mut then) = (side(0), side(1), colour(stage.color_in[2], c));
                left.iter_mut().chain(&mut right).chain([&mut then]).for_each(|v| v.art = s.full.wrap(v.art));
                let gated = s.gate(equal, &left.iter().collect::<Vec<_>>(), &right.iter().collect::<Vec<_>>(), &then)?;
                let d = colour(stage.color_in[3], c);
                let v = Value { whole: s.add(&d.whole, &gated.whole), kept: s.add(&d.kept, &gated.kept), art: s.full.add(d.art, gated.art) };
                *made = if stage.color_clamp != 0 { s.clamped(v) } else { v };
            }
        }
        let mut v = [0, 1, 2, 3].map(|k: usize| alpha(stage.alpha_in[k]));
        v[..3].iter_mut().for_each(|v| v.art = s.full.wrap(v.art));
        made[3] = if stage.alpha_op <= 1 {
            s.combine([&v[0], &v[1], &v[2], &v[3]], stage.alpha_op, stage.alpha_bias, stage.alpha_scale, stage.alpha_clamp)?
        } else {
            // The alpha's compares take the alpha, whatever channels the colour's take.
            let gated = s.gate(stage.alpha_op % 2 == 1, &[&v[0]], &[&v[1]], &v[2])?;
            let sum = Value { whole: s.add(&v[3].whole, &gated.whole), kept: s.add(&v[3].kept, &gated.kept), art: s.full.add(v[3].art, gated.art) };
            if stage.alpha_clamp != 0 { s.clamped(sum) } else { sum }
        };
        let (to_colour, to_alpha) = (stage.color_out as usize & 3, stage.alpha_out as usize & 3);
        let [r, g, b, a] = made;
        registers[to_colour][0] = r;
        registers[to_colour][1] = g;
        registers[to_colour][2] = b;
        registers[to_alpha][3] = a;
    }
    // The picture is the last stage's outputs, whatever register they went to.
    let (last_colour, last_alpha) = m.stages[..count].last().map_or((0, 0), |l| (l.color_out as usize & 3, l.alpha_out as usize & 3));
    let out = [registers[last_colour][0].clone(), registers[last_colour][1].clone(), registers[last_colour][2].clone(), registers[last_alpha][3].clone()];
    finish(s, out, Cover::of(m))
}

/// The parts of the final colour, by what multiplies them.
fn finish(mut s: Splitter, out: [Value; 4], cover: Cover) -> Result<Split, String> {
    let colour_tags = out[..3].iter().fold(0, |t, v| t | tags_of(&v.whole));
    let alpha_tags = tags_of(&out[3].whole);
    let lit = out[..3].iter().any(|v| tags_of(&v.kept) & LIGHT != 0);
    let mut base: [Sum; 3] = Default::default();
    let mut glow: [Sum; 3] = Default::default();
    for c in 0..3 {
        for (product, &factor) in &out[c].kept {
            let has_light = product.iter().any(|a| a.tag() & LIGHT != 0);
            // Full light: a lit channel is 1, a toon ramp its lit end.
            let mut f = factor;
            let mut rest = Product::new();
            for &a in product {
                match a {
                    Atom::Lit(..) => {}
                    Atom::Seen { fetch, tag } if tag & LIGHT != 0 => {
                        let top = s.arena.put(Node::RampTop(fetch.map, fetch.channel));
                        f = s.arena.mul(f, top);
                    }
                    other => rest.push(other),
                }
            }
            let part = Sum::from([(rest, f)]);
            let into = if has_light || !lit { &mut base[c] } else { &mut glow[c] };
            *into = s.add(into, &part);
        }
    }
    // What the screen takes is 0 to 1; a picture that does not use its alpha has none.
    let mut art = [0, 1, 2, 3].map(|c: usize| s.full.clamp(out[c].art));
    if !cover.reads_alpha() {
        art[3] = s.full.number(1.0);
    }
    // The surface factor of every view-dependent product, at full light and with the vertex colour left out.
    let mut mirror = [s.arena.number(0.0); 3];
    let mut has_mirror = false;
    for c in 0..3 {
        let products: Vec<(Product, Id)> = out[c].whole.iter().map(|(p, &f)| (p.clone(), f)).collect();
        for (product, factor) in products {
            if product.iter().any(|a| a.tag() & VIEW != 0) {
                has_mirror = true;
                mirror[c] = s.arena.add(mirror[c], factor);
            }
        }
    }
    let used = colour_tags | if cover.reads_alpha() { alpha_tags } else { 0 };
    if cover.reads_alpha() && alpha_tags & (VIEW | SCREEN) != 0 {
        s.review.insert(Review::ViewInAlpha);
    }
    if used & SCREEN != 0 {
        s.review.insert(Review::ReadsScreen);
    }
    let empty = base.iter().chain(&glow).all(BTreeMap::is_empty);
    if empty && has_mirror {
        // A surface map in the mirror's factor is the art (a metal's tint); constants alone say nothing but a tint.
        let mut maps = BTreeSet::new();
        for &id in &mirror {
            s.arena.maps(id, &mut maps);
        }
        if maps.is_empty() {
            s.review.insert(Review::OnlyView);
        }
    }
    let mut view_maps = BTreeSet::new();
    for sum in out.iter().take(if cover.reads_alpha() { 4 } else { 3 }).map(|v| &v.whole) {
        for atom in sum.keys().flatten() {
            if let Atom::Seen { fetch, tag } = atom {
                if tag & (VIEW | SCREEN) != 0 {
                    view_maps.insert(fetch.map);
                }
            }
        }
    }
    for gate in &s.gates {
        for atom in gate.left.iter().chain(&gate.right).flat_map(|x| x.keys().flatten()) {
            if let Atom::Seen { fetch, tag } = atom {
                if tag & (VIEW | SCREEN) != 0 {
                    view_maps.insert(fetch.map);
                }
            }
        }
    }
    let opacity = if cover.reads_alpha() {
        out[3].kept.clone()
    } else {
        let one = s.arena.number(1.0);
        Sum::from([(Product::new(), one)])
    };
    let mut surface_maps = BTreeSet::new();
    for sum in base.iter().chain(&glow).chain([&opacity]) {
        for &f in sum.values() {
            s.arena.maps(f, &mut surface_maps);
        }
    }
    art.iter().for_each(|&id| s.full.maps(id, &mut surface_maps));
    if has_mirror {
        mirror.iter().for_each(|&id| s.arena.maps(id, &mut surface_maps));
    }
    let whole = out.map(|v| v.whole);
    Ok(Split {
        arena: s.arena,
        full: s.full,
        whole,
        base,
        glow,
        art,
        mirror: has_mirror.then_some(mirror),
        opacity,
        cover,
        lit,
        mixed: s.mixed,
        shade: s.shade,
        under_read: s.under_read,
        ramp: s.ramp,
        sunk: s.sunk,
        tags: used | if surface_maps.is_empty() { 0 } else { SURFACE },
        view_maps,
        surface_maps,
        review: s.review,
        bounded: s.bounded,
        gates: s.gates,
        seen: s.seen,
    })
}

/// The mean of the game's own light on the side of a character that is seen, its lights and ambient together (0 to 1): 0.499,
/// 0.521 and 0.514 over the 200 entries of LightData.bcsv for the three kinds of character. Full light is rare there.
const SEEN_LIGHT: f64 = 0.52;

impl Split {
    /// What the stages take off a lit colour whatever its light (`art * light + register`, the register under 0), as the
    /// surface's own colour loses it: [red, green, blue], 0 or less, beside what `art` holds of it already. The game shows
    /// such a thing at SEEN_LIGHT, where the same number is a larger share of the colour: a penguin's grey picture less
    /// (50, 42, 0) is navy there, and pale at the full light `art` is read at. A register added on top is a floor of light
    /// and no paint, and stays as it is. A picture or a mask shown without light can lift a register under 0, at the point
    /// itself, and then it takes that much less (a Hungry Luma came out black by its register alone); it never takes more:
    /// what a picture takes off a lit picture is the art itself, shading and seams, and no hue of a register (grass, wood
    /// and moss came out black by it).
    /// Only what the registers take off a channel beyond the least they take off the three counts: that is the hue. What all
    /// three lose alike is dark and no hue, `art` holds it already, and how dark a thing is seen is the light's: a spiked
    /// mine, green and cream less (30, 30, 30), was black in the shade by losing it twice. The least is told before any
    /// picture lifts it: a picture lifts red more than blue by its own hue, and wood less (70, 70, 70) came out brick red.
    pub fn taken(&self, inputs: &dyn Inputs) -> [f64; 3] {
        if !self.lit {
            return [0.0; 3];
        }
        let less = [0, 1, 2].map(|c: usize| self.run(&self.glow[c], &NoPicture(inputs)).min(0.0));
        let alike = less[0].max(less[1]).max(less[2]);
        [0, 1, 2].map(|c| (less[c] - alike).max(self.run(&self.glow[c], inputs).min(0.0)) * (1.0 / SEEN_LIGHT - 1.0))
    }

    /// A sum's value.
    pub fn run(&self, sum: &Sum, inputs: &dyn Inputs) -> f64 {
        sum.iter()
            .map(|(product, &factor)| {
                let atoms: f64 = product
                    .iter()
                    .map(|&a| match a {
                        Atom::Gate { number, .. } => {
                            let gate = &self.gates[number as usize];
                            let side = |sums: &[Sum]| sums.iter().map(|x| self.run(x, inputs)).collect::<Vec<f64>>();
                            let (l, r) = (side(&gate.left), side(&gate.right));
                            f64::from(u8::from(if gate.equal { l == r } else { l > r }))
                        }
                        other => inputs.atom(other),
                    })
                    .product();
                atoms * self.arena.run(factor, inputs)
            })
            .sum()
    }

    /// Every view- or screen-dependent atom the enhanced and traced pictures could read: none, by construction. C-04
    /// walks it for each material all the same, gates and all, so that a change here cannot bring one back unseen.
    pub fn reachable_view(&self) -> usize {
        fn count(split: &Split, sum: &Sum) -> usize {
            sum.keys()
                .flatten()
                .map(|a| match a {
                    Atom::Gate { number, .. } => {
                        let gate = &split.gates[*number as usize];
                        gate.left.iter().chain(&gate.right).map(|x| count(split, x)).sum()
                    }
                    other => usize::from(other.tag() & (VIEW | SCREEN) != 0),
                })
                .sum()
        }
        let mut read = BTreeSet::new();
        self.art.iter().for_each(|&id| self.full.maps(id, &mut read));
        let sums: usize = self.base.iter().chain(&self.glow).chain([&self.opacity]).map(|x| count(self, x)).sum();
        sums + read.intersection(&self.seen).count()
    }

    /// The constants the kept parts read, and whether each is a tint (a colour multiplied in, channel by channel) or
    /// says how the surface is (a mask, a threshold, an opacity).
    pub fn rows(&self) -> BTreeMap<Row, bool> {
        let mut out: BTreeMap<Row, bool> = BTreeMap::new();
        for (channel, sums) in [(0usize, [&self.base[0], &self.glow[0]]), (1, [&self.base[1], &self.glow[1]]), (2, [&self.base[2], &self.glow[2]])] {
            let mut ids: Vec<Id> = sums.iter().flat_map(|s| s.values().copied()).collect();
            ids.extend(self.mirror.map(|m| m[channel]));
            for id in ids {
                self.arena.walk(id, &mut |n| {
                    if let Node::Row(row) = n {
                        let own = match row {
                            Row::Register(_, c) | Row::Constant(_, c) | Row::Material(_, c) => *c as usize == channel,
                        };
                        out.entry(*row).and_modify(|t| *t &= own).or_insert(own);
                    }
                });
            }
        }
        for &id in self.opacity.values() {
            self.arena.walk(id, &mut |n| {
                if let Node::Row(row) = n {
                    out.insert(*row, false);
                }
            });
        }
        out
    }

    /// The split program as text, one form for every material that differs only in which maps, constants and registers it
    /// names: maps and rows are numbered by first use, values left out.
    pub fn canonical(&self) -> String {
        let mut names = Names::default();
        let mut text = String::new();
        let mut sums: Vec<(&str, &Sum)> = Vec::new();
        for (label, set) in [("b", &self.base), ("g", &self.glow)] {
            sums.extend(set.iter().map(|x| (label, x)));
        }
        sums.push(("o", &self.opacity));
        for (label, sum) in sums {
            text.push_str(label);
            for (product, &factor) in sum {
                text.push('[');
                for a in product {
                    match a {
                        Atom::Lit(n, c) => text.push_str(&format!("L{n}{c}")),
                        Atom::Vertex(n, c) => text.push_str(&format!("V{n}{c}")),
                        Atom::Seen { .. } => text.push('S'),
                        Atom::Gate { number, .. } => text.push_str(&format!("G{number}")),
                    }
                }
                text.push(']');
                names.write(&self.arena, factor, &mut text);
            }
            text.push(';');
        }
        if let Some(mirror) = self.mirror {
            text.push('m');
            for id in mirror {
                names.write(&self.arena, id, &mut text);
            }
            text.push(';');
        }
        text.push_str(self.cover.name());
        text.push_str(if self.lit { " lit" } else { " unlit" });
        for r in &self.review {
            text.push_str(match r {
                Review::ViewInCompare => " vc",
                Review::ViewInAlpha => " va",
                Review::OnlyView => " vo",
                Review::ReadsScreen => " rs",
                Review::ArtInShade => " as",
            });
        }
        text
    }

    /// The kept maps in the order the canonical text first names them: the order a signature hashes them in.
    pub fn maps_in_order(&self) -> Vec<u8> {
        let mut names = Names::default();
        let mut text = String::new();
        for sum in self.base.iter().chain(&self.glow).chain([&self.opacity]) {
            for &factor in sum.values() {
                names.write(&self.arena, factor, &mut text);
            }
        }
        for id in self.mirror.iter().flatten() {
            names.write(&self.arena, *id, &mut text);
        }
        names.maps
    }

    /// The rows in the same order, each with whether it is a tint.
    pub fn rows_in_order(&self) -> Vec<(Row, bool)> {
        let tint = self.rows();
        let mut names = Names::default();
        let mut text = String::new();
        for sum in self.base.iter().chain(&self.glow).chain([&self.opacity]) {
            for &factor in sum.values() {
                names.write(&self.arena, factor, &mut text);
            }
        }
        for id in self.mirror.iter().flatten() {
            names.write(&self.arena, *id, &mut text);
        }
        names.full_rows.into_iter().map(|r| (r, tint.get(&r).copied().unwrap_or(false))).collect()
    }
}

/// Numbers by first use.
#[derive(Default)]
struct Names {
    maps: Vec<u8>,
    coords: Vec<u8>,
    rows: Vec<(u8, u8)>,
    full_rows: Vec<Row>,
}

impl Names {
    fn at<T: PartialEq>(list: &mut Vec<T>, v: T) -> usize {
        match list.iter().position(|x| *x == v) {
            Some(n) => n,
            None => {
                list.push(v);
                list.len() - 1
            }
        }
    }
    fn write(&mut self, arena: &Arena, id: Id, text: &mut String) {
        match arena.nodes[id as usize] {
            Node::Number(bits) => text.push_str(&format!("{:.4}", f64::from_bits(bits))),
            Node::Row(row) => {
                let (kind, number, channel) = match row {
                    Row::Register(n, c) => (0u8, n, c),
                    Row::Constant(n, c) => (1, n, c),
                    Row::Material(n, c) => (2, n, c),
                };
                Self::at(&mut self.full_rows, row);
                text.push_str(&format!("k{}.{channel}", Self::at(&mut self.rows, (kind, number))));
            }
            Node::Vertex(n, c) => text.push_str(&format!("v{n}{c}")),
            Node::Map(f) => {
                let (m, c) = (Self::at(&mut self.maps, f.map), Self::at(&mut self.coords, f.coord));
                text.push_str(&format!("t{m}u{c}{}.{}", if f.warped { "w" } else { "" }, f.channel));
            }
            Node::RampTop(map, c) => {
                let m = Self::at(&mut self.maps, map);
                text.push_str(&format!("r{m}.{c}"));
            }
            Node::Add(a, b) => self.pair('+', arena, a, b, text),
            Node::Mul(a, b) => self.pair('*', arena, a, b, text),
            Node::Clamp(a) | Node::Wrap(a) => {
                text.push_str("sat(");
                self.write(arena, a, text);
                text.push(')');
            }
            Node::Greater(a, b, v) | Node::Equal(a, b, v) => {
                text.push_str(if matches!(arena.nodes[id as usize], Node::Greater(..)) { "gt(" } else { "eq(" });
                for x in [a, b, v] {
                    self.write(arena, x, text);
                    text.push(',');
                }
                text.push(')');
            }
            Node::Key(a, b, c) => {
                for x in [a, b, c] {
                    self.write(arena, x, text);
                    text.push('|');
                }
            }
        }
    }
    fn pair(&mut self, op: char, arena: &Arena, a: Id, b: Id, text: &mut String) {
        text.push('(');
        self.write(arena, a, text);
        text.push(op);
        self.write(arena, b, text);
        text.push(')');
    }
}

/// Every symbol worth a number a test or a census gives it: the split checked against the stages run as they are.
pub struct Numbers<'a> {
    pub m: &'a MaterialIr,
    /// Map n's sample (r, g, b, a).
    pub maps: &'a dyn Fn(u8) -> [f64; 4],
    /// A colour channel's light and its vertex colour.
    pub lit: &'a dyn Fn(u8, u8) -> f64,
    pub vertex: &'a dyn Fn(u8, u8) -> f64,
}

/// A material's constant.
pub fn row_value(m: &MaterialIr, row: Row) -> f64 {
    match row {
        Row::Register(n, c) => f64::from(m.registers[n as usize][c as usize]) / 255.0,
        Row::Constant(n, c) => f64::from(m.constants[n as usize][c as usize]) / 255.0,
        Row::Material(n, c) => f64::from(m.material_color[n as usize][c as usize]) / 255.0,
    }
}

impl Inputs for Numbers<'_> {
    fn map(&self, fetch: Fetch) -> f64 {
        (self.maps)(fetch.map)[fetch.channel as usize]
    }
    fn ramp_top(&self, map: u8, channel: u8) -> f64 {
        (self.maps)(map)[channel as usize]
    }
    fn row(&self, row: Row) -> f64 {
        row_value(self.m, row)
    }
    fn atom(&self, atom: Atom) -> f64 {
        match atom {
            Atom::Lit(n, c) => (self.lit)(n, c),
            Atom::Vertex(n, c) => (self.vertex)(n, c),
            Atom::Seen { fetch, .. } => (self.maps)(fetch.map)[fetch.channel as usize],
            Atom::Gate { .. } => 0.0,
        }
    }
}

/// How a split compares with the stages themselves.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Checked {
    /// Every trial in which no stage clamped or wrapped agrees; how many there were and the largest difference.
    Agrees { trials: u32, worst: f64 },
    /// Every trial met a clamp or a wrap (a constant past 1 brings one at any input), so the sums were compared with the
    /// stages run with neither, for every trial: the algebra is right and only the Wii's 8-bit limits differ.
    Open { trials: u32, worst: f64 },
}

/// The stages run with no clamp and no wrap, in double precision: material_marks.rs `evaluate` without the 8-bit limits,
/// written apart from the split so that it can judge it.
fn run_open(m: &MaterialIr, map: &dyn Fn(u8) -> [f64; 4], raster: &dyn Fn(u8) -> [f64; 4]) -> [f64; 4] {
    let swap = |v: [f64; 4], t: &[u8; 4]| t.map(|c| v[c as usize & 3]);
    let constant = |sel: u8, c: usize| match sel {
        0..=7 => FRACTION[sel as usize],
        0x0C..=0x0F => f64::from(m.constants[sel as usize - 0x0C][c]) / 255.0,
        _ => f64::from(m.constants[(sel as usize - 0x10) % 4][(sel as usize - 0x10) / 4]) / 255.0,
    };
    let mut reg = [[1.0f64; 4]; 4];
    for (r, row) in reg.iter_mut().enumerate().skip(1) {
        *row = m.registers[r - 1].map(|v| f64::from(v) / 255.0);
    }
    let count = (m.pixel_stage_count as usize).min(m.stages.len());
    let (mut colour_at, mut alpha_at) = (0, 0);
    for s in &m.stages[..count] {
        let tex = if s.map == 0xFF { [0.0; 4] } else { swap(map(s.map), &m.swaps[s.texture_swap as usize & 3]) };
        let ras = swap(raster(s.channel), &m.swaps[s.raster_swap as usize & 3]);
        let colour = |sel: u8, c: usize| match sel & 15 {
            0 | 2 | 4 | 6 => reg[sel as usize / 2][c],
            1 | 3 | 5 | 7 => reg[sel as usize / 2][3],
            8 => tex[c],
            9 => tex[3],
            10 => ras[c],
            11 => ras[3],
            12 => 1.0,
            13 => 128.0 / 255.0,
            14 => constant(s.color_constant, c),
            _ => 0.0,
        };
        let alpha = |sel: u8| match sel & 7 {
            0..=3 => reg[sel as usize & 3][3],
            4 => tex[3],
            5 => ras[3],
            6 => constant(s.alpha_constant, 3),
            _ => 0.0,
        };
        let finish = |op: u8, bias: u8, scale: u8, [a, b, c, d]: [f64; 4]| {
            let mix = a + (b - a) * c;
            let offset = [0.0, 128.0 / 255.0, -128.0 / 255.0][bias as usize % 3];
            (d + if op == 1 { -mix } else { mix } + offset) * [1.0, 2.0, 4.0, 0.5][scale as usize & 3]
        };
        let passes = |op: u8, left: f64, right: f64| if op & 1 == 1 { left == right } else { left > right };
        let mut made = [0.0; 4];
        for (c, out) in made.iter_mut().enumerate().take(3) {
            let v = s.color_in.map(|sel| colour(sel, c));
            *out = if s.color_op <= 1 {
                finish(s.color_op, s.color_bias, s.color_scale, v)
            } else {
                let key = |sel: u8| -> Vec<f64> {
                    // One channel alone in the last form; else the first one, two or three, the highest first.
                    match (s.color_op as usize - 8) / 2 {
                        3 => vec![colour(sel, c)],
                        n => (0..=n).rev().map(|i| colour(sel, i)).collect(),
                    }
                };
                let (l, r) = (key(s.color_in[0]), key(s.color_in[1]));
                v[3] + if (s.color_op & 1 == 1 && l == r) || (s.color_op & 1 == 0 && l > r) { v[2] } else { 0.0 }
            };
        }
        let v = s.alpha_in.map(alpha);
        made[3] = if s.alpha_op <= 1 {
            finish(s.alpha_op, s.alpha_bias, s.alpha_scale, v)
        } else {
            v[3] + if passes(s.alpha_op, v[0], v[1]) { v[2] } else { 0.0 }
        };
        (colour_at, alpha_at) = (s.color_out as usize & 3, s.alpha_out as usize & 3);
        reg[colour_at][..3].copy_from_slice(&made[..3]);
        reg[alpha_at][3] = made[3];
    }
    [reg[colour_at][0], reg[colour_at][1], reg[colour_at][2], reg[alpha_at][3]]
}

/// The split's whole sums against the stages, for `trials` sets of inputs picked by `seed`: against the cook's own
/// evaluator (material_marks.rs evaluate, the generated programs' combiner) wherever no stage clamps or wraps, and, for
/// a material that always does, against the stages with neither (`run_open`).
pub fn check(m: &MaterialIr, split: &Split, trials: u32, seed: u64) -> Result<Checked, String> {
    let count = (m.pixel_stage_count as usize).min(m.stages.len());
    // The evaluator gives register 0: a program whose last stage writes another is compared with neither limit.
    let direct = m.stages[..count].last().map_or(true, |l| l.color_out & 3 == 0 && l.alpha_out & 3 == 0);
    let mut held = (0u32, 0.0f64);
    if direct {
        held = compare(m, split, trials, seed, true)?;
    }
    if held.0 > 0 {
        return Ok(Checked::Agrees { trials: held.0, worst: held.1 });
    }
    let mut open = m.clone();
    for s in &mut open.stages {
        (s.color_clamp, s.alpha_clamp) = (0, 0);
    }
    let free = self::split(&open)?;
    let (trials, worst) = compare(&open, &free, trials, seed, false)?;
    Ok(Checked::Open { trials, worst })
}

/// `art` against the cook's 8-bit evaluator with every light at 1, for a material with no painted reflection: limits and
/// wraps are in both, so every trial counts. The largest difference, or None where a reflection was taken out.
pub fn check_art(m: &MaterialIr, split: &Split, trials: u32, seed: u64) -> Option<f64> {
    if split.mixed || split.tags & (VIEW | SCREEN) != 0 || split.review.contains(&Review::ArtInShade) || split.gates.iter().any(|g| {
        g.left.iter().chain(&g.right).any(|x| tags_of(x) & (VIEW | SCREEN) != 0)
    }) {
        return None;
    }
    let count = (m.pixel_stage_count as usize).min(m.stages.len());
    if m.stages[..count].last().is_some_and(|l| l.color_out & 3 != 0 || l.alpha_out & 3 != 0) {
        return None;
    }
    let mut random = random_from(seed);
    let mut worst = 0.0f64;
    for _ in 0..trials {
        let maps: Vec<[f64; 4]> = (0..16).map(|_| [0, 1, 2, 3].map(|_| random())).collect();
        let vertex: Vec<f64> = (0..8).map(|_| random()).collect();
        let map = |n: u8| maps[n as usize & 15];
        let paint = |n: u8, c: u8| vertex[(n as usize & 1) * 4 + c as usize];
        let inputs = Numbers { m, maps: &map, lit: &|_, _| 1.0, vertex: &paint };
        let raster = |code: u8| raster_of(m, code, &paint, &|_, _| 1.0);
        let want = super::material_marks::evaluate(m, &|n| map(n).map(|v| v as f32), &|n| raster(n).map(|v| v as f32));
        for c in 0..if split.cover.reads_alpha() { 4 } else { 3 } {
            worst = worst.max((split.full.run(split.art[c], &inputs) - f64::from(want[c]).clamp(0.0, 1.0)).abs());
        }
    }
    Some(worst)
}

/// xorshift64*: the same numbers (0 to 1) on every system.
fn random_from(seed: u64) -> impl FnMut() -> f64 {
    let mut state = seed | 1;
    move || {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        (state.wrapping_mul(0x2545_F491_4F6C_DD1D) >> 40) as f64 / (1u64 << 24) as f64
    }
}

/// What a stage reads of colour channel `code` (its order's code).
fn raster_of(m: &MaterialIr, code: u8, paint: &dyn Fn(u8, u8) -> f64, lit: &dyn Fn(u8, u8) -> f64) -> [f64; 4] {
    let n = match code {
        4 => 0u8,
        5 => 1,
        _ => return [0.0; 4],
    };
    [0u8, 1, 2, 3].map(|c| {
        if u32::from(n) >= m.channel_count {
            return paint(n, c);
        }
        let ch = &m.channels[2 * n as usize + usize::from(c == 3)];
        let colour = if ch.material_source != 0 { paint(n, c) } else { row_value(m, Row::Material(n, c)) };
        if ch.enable != 0 { colour * lit(n, c) } else { colour }
    })
}

/// How many trials could be compared, and the largest difference. `limited`: against the 8-bit evaluator, at the trials
/// that meet none of its limits; else against the open one, at all of them.
fn compare(m: &MaterialIr, split: &Split, trials: u32, seed: u64, limited: bool) -> Result<(u32, f64), String> {
    let mut random = random_from(seed);
    let (mut compared, mut worst) = (0u32, 0.0f64);
    for trial in 0..trials {
        // Darker inputs in later trials: bright ones reach a clamp in most programs.
        let level = 1.0 / f64::from(1 + trial % 8);
        let maps: Vec<[f64; 4]> = (0..16).map(|_| [0, 1, 2, 3].map(|_| random() * level)).collect();
        let light: Vec<f64> = (0..8).map(|_| random() * level).collect();
        let vertex: Vec<f64> = (0..8).map(|_| random() * level).collect();
        let map = |n: u8| maps[n as usize & 15];
        let lit = |n: u8, c: u8| light[(n as usize & 1) * 4 + c as usize];
        let paint = |n: u8, c: u8| vertex[(n as usize & 1) * 4 + c as usize];
        let inputs = Numbers { m, maps: &map, lit: &lit, vertex: &paint };
        if limited && !split.bounded.iter().all(|b| (-1e-9..=1.0 + 1e-9).contains(&split.run(b, &inputs))) {
            continue;
        }
        let raster = |code: u8| raster_of(m, code, &paint, &lit);
        let want = if limited {
            super::material_marks::evaluate(m, &|n| map(n).map(|v| v as f32), &|n| raster(n).map(|v| v as f32)).map(f64::from)
        } else {
            run_open(m, &map, &raster)
        };
        compared += 1;
        for c in 0..4 {
            let got = split.run(&split.whole[c], &inputs);
            let off = (got - want[c]).abs();
            worst = worst.max(off);
            if off > if limited { 2e-4 } else { 1e-9 } {
                return Err(format!("channel {c}: the split gives {got:.6}, the stages {:.6}", want[c]));
            }
        }
    }
    Ok((compared, worst))
}

#[cfg(test)]
mod tests {
    use super::super::model_ir::{ChannelIr, CoordMatrixIr, StageIr};
    use super::*;

    fn stage(map: u8, coord: u8, colour: [u8; 4], alpha: [u8; 4]) -> StageIr {
        StageIr {
            map,
            coord,
            channel: 4,
            color_in: colour,
            color_clamp: 1,
            alpha_in: alpha,
            alpha_clamp: 1,
            color_constant: 0x0C,
            alpha_constant: 0x1C,
            ..Default::default()
        }
    }

    /// Map 0 by the mesh's coordinate, map 1 by the normal, channel 0 lit, the material colour white.
    fn material(stages: Vec<StageIr>) -> MaterialIr {
        MaterialIr {
            pixel_stage_count: stages.len() as u32,
            stages,
            channel_count: 1,
            channels: [ChannelIr { enable: 1, light_mask: 1, ..Default::default() }, ChannelIr::default(), ChannelIr::default(), ChannelIr::default()],
            material_color: [[255; 4]; 2],
            registers: [[20, 40, 60, 80]; 4],
            constants: [[100, 50, 25, 200]; 4],
            coords: vec![CoordIr { kind: 1, source: 4, matrix: NONE }, CoordIr { kind: 1, source: 1, matrix: 0 }],
            matrices: vec![CoordMatrixIr { slot: 0, projection: 0, info: 7, center: [0.0; 3], scale: [1.0; 2], rotation: 0.0, translation: [0.0; 2], effect: [[0.0; 4]; 4] }],
            textures: vec![0, 1],
            swaps: [[0, 1, 2, 3]; 4],
            alpha_comp0: 7,
            alpha_comp1: 7,
            ..Default::default()
        }
    }

    fn at(split: &Split, m: &MaterialIr, sum: &Sum, maps: &dyn Fn(u8) -> [f64; 4]) -> f64 {
        split.run(sum, &Numbers { m, maps, lit: &|_, _| 1.0, vertex: &|_, _| 1.0 })
    }

    const ART: [u8; 4] = [15, 8, 10, 15]; // map times light

    #[test]
    fn a_washed_out_clamp_gets_its_hue_back_and_a_saturated_one_keeps_it() {
        // Skin painted bright: the clamp leaves it even, so the painted hue returns at the clamped brightness.
        let skin = hue_kept([1.0, 1.0, 0.88], [1.6, 1.04, 0.88]);
        assert!(skin[0] == 1.0 && (skin[1] - 0.65).abs() < 1e-9 && (skin[2] - 0.55).abs() < 1e-9, "{skin:?}");
        // A yellow plate whose red passes white: the game shows yellow, never the orange under the clamp.
        assert_eq!(hue_kept([1.0, 0.9, 0.0], [1.3, 0.9, 0.0]), [1.0, 0.9, 0.0]);
        // Between the two, part of each.
        let part = hue_kept([1.0, 1.0, 0.25], [2.0, 1.0, 0.25]);
        assert!(part[1] > 0.5 && part[1] < 1.0, "{part:?}");
    }

    #[test]
    fn an_added_reflection_leaves_the_art_alone() {
        // art * light, then + reflection * constant 0.
        let m = material(vec![stage(0, 0, ART, [7, 7, 7, 4]), stage(1, 1, [15, 8, 14, 0], [7, 7, 7, 0])]);
        let s = split(&m).unwrap();
        assert!(s.lit && s.tags & VIEW != 0 && !s.mixed && s.review.is_empty());
        assert_eq!((s.view_maps.iter().copied().collect::<Vec<_>>(), s.reachable_view()), (vec![1], 0));
        let maps = |n: u8| if n == 0 { [0.5, 0.25, 0.125, 1.0] } else { [0.9; 4] };
        for (c, want) in [0.5, 0.25, 0.125].into_iter().enumerate() {
            assert!((at(&s, &m, &s.base[c], &maps) - want).abs() < 1e-9, "the base is the art");
            let mask = s.arena.run(s.mirror.unwrap()[c], &Numbers { m: &m, maps: &maps, lit: &|_, _| 1.0, vertex: &|_, _| 1.0 });
            assert!((mask - f64::from([100, 50, 25][c]) / 255.0).abs() < 1e-9, "the mask is the constant");
        }
        assert!(matches!(check(&m, &s, 64, 7).unwrap(), Checked::Agrees { trials: 8.., .. }));
    }

    #[test]
    fn a_reflection_mixed_over_the_art_gives_its_share_back() {
        // lerp(art * light, reflection, constant): half of the art would be missing if the mix were only cut.
        let m = material(vec![stage(0, 0, ART, [7, 7, 7, 4]), stage(1, 1, [0, 8, 14, 15], [7, 7, 7, 0])]);
        let s = split(&m).unwrap();
        assert!(s.mixed);
        let maps = |n: u8| if n == 0 { [0.5; 4] } else { [0.9; 4] };
        assert!((at(&s, &m, &s.base[0], &maps) - 0.5).abs() < 1e-9);
        assert_eq!(s.reachable_view(), 0);
        assert!(matches!(check(&m, &s, 64, 11).unwrap(), Checked::Agrees { trials: 8.., .. }));
    }

    /// A floor, a plate: the reflection read first, then a stage that lays it by a picture over a side with none.
    fn laid_by_a_picture(colour: [u8; 4], register: i16) -> MaterialIr {
        let mut m = material(vec![stage(1, 1, [15, 15, 15, 8], [7, 7, 7, 7]), stage(0, 0, colour, [7, 7, 7, 7])]);
        m.registers = [[register; 4]; 4];
        m
    }

    /// The base a split gives where map 0 is `picture`, at full light; the maps of the mesh it reads.
    fn base_of(m: &MaterialIr, picture: f64) -> (f64, BTreeSet<u8>) {
        let s = split(m).unwrap();
        assert!(s.mixed && s.reachable_view() == 0);
        assert!(matches!(check(m, &s, 64, 5).unwrap(), Checked::Agrees { trials: 8.., .. }));
        let maps = |n: u8| if n == 0 { [picture; 4] } else { [0.9; 4] };
        let base = at(&s, m, &s.base[0], &maps) + at(&s, m, &s.glow[0], &maps);
        // The art a record is fitted to says the same as the base.
        let art = s.full.run(s.art[0], &Numbers { m, maps: &maps, lit: &|_, _| 1.0, vertex: &|_, _| 1.0 });
        assert!((art - base).abs() < 1e-9, "the art {art}, the base {base}");
        let mut read = BTreeSet::new();
        s.art[..3].iter().for_each(|&id| s.full.maps(id, &mut read));
        (base, read.into_iter().map(|f| f.map).collect())
    }

    #[test]
    fn a_picture_that_lays_a_reflection_over_a_plain_colour_is_the_art() {
        // lerp(C1, reflection, picture): the picture over black, and over a grey toward white by the picture.
        for (register, picture, want) in [(0, 0.25, 0.25), (0, 0.75, 0.75), (51, 0.25, 0.2 + 0.8 * 0.25)] {
            let (base, read) = base_of(&laid_by_a_picture([4, 0, 8, 15], register), picture);
            assert!((base - want).abs() < 1e-9, "C1 {register}, the picture {picture}: {base}, not {want}");
            assert_eq!(read, BTreeSet::from([0]), "the picture is read");
        }
        // Over white itself the picture is in what the reflection leaves of it.
        let (base, read) = base_of(&laid_by_a_picture([12, 0, 8, 15], 0), 0.25);
        assert!((base - 0.75).abs() < 1e-9 && read == BTreeSet::from([0]), "{base} {read:?}");
    }

    #[test]
    fn a_paint_reads_the_reflection_a_picture_lays_over_it_at_its_level() {
        // lerp(C1 0.2, reflection, picture 0.5): white gives 0.6, a reflection at 0.25 gives 0.225. The sums stay.
        let m = laid_by_a_picture([4, 0, 8, 15], 51);
        let (white, dim) = (split(&m).unwrap(), split_under(&m, 0.25).unwrap());
        assert!(white.under_read && dim.under_read);
        assert_eq!((&white.base, &white.glow, &white.whole), (&dim.base, &dim.glow, &dim.whole), "the sums, and so the signature, stay");
        let maps = |n: u8| if n == 0 { [0.5; 4] } else { [0.9; 4] };
        let art = |s: &Split| s.full.run(s.art[0], &Numbers { m: &m, maps: &maps, lit: &|_, _| 1.0, vertex: &|_, _| 1.0 });
        assert!((art(&white) - 0.6).abs() < 1e-9 && (art(&dim) - 0.225).abs() < 1e-9, "{} {}", art(&white), art(&dim));
        // A mix with no picture over a plain colour reads no reflection.
        assert!(!split_under(&laid_by_a_picture([0, 10, 8, 15], 0), 0.25).unwrap().under_read);
    }

    #[test]
    fn a_picture_that_lays_light_over_a_reflection_is_the_art() {
        // lerp(reflection, light, picture): the light times the picture.
        for picture in [0.25, 0.75] {
            let (base, read) = base_of(&laid_by_a_picture([0, 10, 8, 15], 0), picture);
            assert!((base - picture).abs() < 1e-9, "the picture {picture}: {base}");
            assert_eq!(read, BTreeSet::from([0]), "the picture is read");
        }
    }

    #[test]
    fn a_side_with_its_own_picture_stays_whole_under_a_reflection() {
        // lerp(reflection, picture, the light) and lerp(picture, reflection, a constant): the share is where the reflection
        // lay, no art, so the picture is whole.
        let (base, read) = base_of(&laid_by_a_picture([0, 8, 14, 15], 0), 0.25);
        assert!((base - 0.25).abs() < 1e-9 && read == BTreeSet::from([0]), "{base} {read:?}");
        let (base, read) = base_of(&laid_by_a_picture([8, 0, 14, 15], 0), 0.25);
        assert!((base - 0.25).abs() < 1e-9 && read == BTreeSet::from([0]), "{base} {read:?}");
    }

    #[test]
    fn a_map_times_a_reflection_is_a_tinted_mirror() {
        // A metal: reflection * art, nothing else.
        let m = material(vec![stage(1, 1, [15, 15, 15, 8], [7, 7, 7, 7]), stage(0, 0, [15, 0, 8, 15], [7, 7, 7, 7])]);
        let s = split(&m).unwrap();
        assert!(s.base.iter().chain(&s.glow).all(BTreeMap::is_empty));
        assert!(s.review.is_empty(), "the mirror's factor holds the art");
        assert_eq!(s.surface_maps.iter().map(|f| f.map).collect::<BTreeSet<_>>(), BTreeSet::from([0]));
    }

    #[test]
    fn a_reflection_alone_is_listed() {
        // Star Bits: a constant times the highlight, nothing of the surface's.
        let m = material(vec![stage(1, 1, [15, 8, 14, 15], [7, 7, 7, 7])]);
        assert_eq!(split(&m).unwrap().review, BTreeSet::from([Review::OnlyView]));
    }

    #[test]
    fn a_view_dependent_alpha_is_listed_only_where_the_picture_uses_it() {
        let mut m = material(vec![stage(0, 0, ART, [7, 7, 7, 7]), stage(1, 1, [15, 15, 15, 0], [7, 7, 7, 4])]);
        assert!(split(&m).unwrap().review.is_empty(), "an opaque material's alpha shows nowhere");
        (m.blend_type, m.blend_src, m.blend_dst) = (1, 4, 5);
        let s = split(&m).unwrap();
        assert_eq!(s.review, BTreeSet::from([Review::ViewInAlpha]));
        assert!(s.opacity.is_empty(), "no view-dependent opacity is kept");
    }

    #[test]
    fn a_view_dependent_compare_is_listed_and_one_of_the_surface_is_exact() {
        // (map.r > register.r) ? constant : 0, the map by the normal and then by the mesh.
        let mut compare = stage(1, 1, [8, 2, 14, 15], [7, 7, 7, 7]);
        compare.color_op = 8;
        let m = material(vec![compare]);
        let s = split(&m).unwrap();
        assert!(s.review.contains(&Review::ViewInCompare));
        assert_eq!(s.reachable_view(), 0, "the kept side holds no view-dependent value");
        let mut own = compare;
        (own.map, own.coord) = (0, 0);
        let m = material(vec![own]);
        let s = split(&m).unwrap();
        assert!(s.review.is_empty());
        assert!((at(&s, &m, &s.base[0], &|_| [0.9; 4]) - 100.0 / 255.0).abs() < 1e-9);
        assert_eq!(at(&s, &m, &s.base[0], &|_| [0.01; 4]), 0.0);
        assert!(matches!(check(&m, &s, 64, 5).unwrap(), Checked::Agrees { .. }));
    }

    #[test]
    fn a_floor_under_the_light_is_glow() {
        // art * light + register colour.
        let m = material(vec![stage(0, 0, [15, 8, 10, 2], [7, 7, 7, 7])]);
        let s = split(&m).unwrap();
        assert!((at(&s, &m, &s.glow[0], &|_| [0.5; 4]) - 20.0 / 255.0).abs() < 1e-9);
        assert!((at(&s, &m, &s.base[0], &|_| [0.5; 4]) - 0.5).abs() < 1e-9);
    }

    #[test]
    fn a_ramp_between_two_plain_colours_is_read_at_the_reflections_own_level() {
        // A warp pipe: lerp(register 0, register 1, a map read by the normal), then the vertex colour.
        let mut m = material(vec![stage(1, 1, [2, 4, 8, 15], [7, 7, 7, 7])]);
        m.registers[0] = [20, 40, 10, 255];
        m.registers[1] = [120, 220, 60, 255];
        let read = |m: &MaterialIr, s: &Split| {
            let inputs = Numbers { m, maps: &|_| [0.9; 4], lit: &|_, _| 1.0, vertex: &|_, _| 1.0 };
            [0, 1, 2].map(|c: usize| (s.full.run(s.art[c], &inputs) * 255.0).round())
        };
        let (dim, white) = (at_level(&m, split(&m).unwrap(), 0.5), split(&m).unwrap());
        assert!(dim.ramp && white.ramp && !white.under_read);
        assert_eq!(read(&m, &dim), [70.0, 130.0, 35.0], "a paint: half way at a reflection of one half");
        assert_eq!(read(&m, &white), [20.0, 40.0, 10.0], "a metal keeps the end its real reflection lies over");
        assert_eq!((&dim.base, &dim.glow, &dim.whole), (&white.base, &white.glow, &white.whole), "the sums, and so the signature, stay");
        // A plate that pales toward its edge: its own colour is the first, the other is its sheen.
        let mut plate = m.clone();
        plate.registers[0] = [161, 64, 8, 255];
        plate.registers[1] = [194, 137, 145, 255];
        assert_eq!(read(&plate, &at_level(&plate, split(&plate).unwrap(), 0.5)), [161.0, 64.0, 8.0]);
        // An added reflection (its first side nothing) is no ramp.
        let added = material(vec![stage(0, 0, ART, [7, 7, 7, 4]), stage(1, 1, [15, 14, 8, 0], [7, 7, 7, 0])]);
        assert!(!split_under(&added, 0.5).unwrap().ramp);
    }

    #[test]
    fn a_paint_that_takes_a_half_off_for_its_reflections_keeps_its_colour() {
        // Bowser's Star Reactor's tube: vertex colour + lerp(register 0, register 1, a map by the normal), then
        // + vertex colour * a second such map - 1/2.
        let mut first = stage(1, 1, [2, 4, 8, 10], [7, 7, 7, 7]);
        first.channel = 4;
        let mut second = stage(1, 1, [15, 10, 8, 0], [7, 7, 7, 7]);
        (second.channel, second.color_bias) = (4, 2);
        let mut m = material(vec![first, second]);
        m.registers[0] = [57, 57, 57, 190];
        m.registers[1] = [93, 150, 150, 255];
        m.channels[0].enable = 0;
        m.channels[0].material_source = 1;
        let read = |m: &MaterialIr, s: &Split| {
            let inputs = Numbers { m, maps: &|_| [0.9; 4], lit: &|_, _| 1.0, vertex: &|_, c| [44.0, 155.0, 60.0, 255.0][c as usize] / 255.0 };
            [0, 1, 2].map(|c: usize| (s.full.run(s.art[c], &inputs) * 255.0).round())
        };
        let whole = split(&m).unwrap();
        assert!(whole.sunk);
        // At a quarter: 155 + 80 + 39 - 128, as the game shows it over its turns.
        assert_eq!(read(&m, &at_level(&m, split(&m).unwrap(), 0.25)), [0.0, 146.0, 27.0]);
        assert_eq!(read(&m, &whole), [0.0, 84.0, 0.0], "with the half off and the reflections out");
        let raised = at_level(&m, split(&m).unwrap(), 0.25);
        assert_eq!((&raised.base, &raised.glow, &raised.whole), (&whole.base, &whole.glow, &whole.whole), "the sums, and so the signature, stay");
        // The half taken off a picture alone, the reflection added after it, is the picture's own contrast.
        let mut picture = stage(0, 0, ART, [7, 7, 7, 7]);
        picture.color_bias = 2;
        assert!(!split(&material(vec![picture, stage(1, 1, [15, 14, 8, 0], [7, 7, 7, 0])])).unwrap().sunk);
    }

    #[test]
    fn what_is_taken_off_a_lit_colour_is_read_at_the_light_it_is_seen_in() {
        // A penguin's body: map * light + register, the register (-50, -42, 2).
        let mut m = material(vec![stage(0, 0, [15, 8, 10, 2], [7, 7, 7, 7])]);
        m.registers = [[-50, -42, 2, 0]; 4];
        let s = split(&m).unwrap();
        let inputs = Numbers { m: &m, maps: &|_| [0.55; 4], lit: &|_, _| 1.0, vertex: &|_, _| 1.0 };
        let taken = s.taken(&inputs);
        let seen = [0, 1, 2].map(|c: usize| s.full.run(s.art[c], &inputs) + taken[c]);
        // The colour at 0.52 of full light, brought back to full light.
        for (c, register) in [-50.0, -42.0].into_iter().enumerate() {
            assert!((seen[c] - (0.55 * SEEN_LIGHT + register / 255.0) / SEEN_LIGHT).abs() < 1e-9, "channel {c}: {}", seen[c]);
        }
        assert_eq!(taken[2], 0.0, "a register added on top is no paint");
        // What all three lose alike is no hue: a mine's (-30, -30, -30) stays what the art holds of it, and of (-30, -30, -70)
        // blue's 40 counts.
        for (registers, hue) in [([-30, -30, -30, 0], [0.0, 0.0, 0.0]), ([-30, -30, -70, 0], [0.0, 0.0, -40.0])] {
            let mut grey = m.clone();
            grey.registers = [registers; 4];
            let taken = split(&grey).unwrap().taken(&Numbers { m: &grey, maps: &|_| [0.55; 4], lit: &|_, _| 1.0, vertex: &|_, _| 1.0 });
            for c in 0..3 {
                assert!((taken[c] - hue[c] / 255.0 * (1.0 / SEEN_LIGHT - 1.0)).abs() < 1e-9, "{registers:?} channel {c}: {}", taken[c]);
            }
        }
        // The same register under a picture's alpha that is added without light: the whole of it is above 0, and nothing is taken.
        let mut lifted = m.clone();
        lifted.stages = vec![stage(0, 0, [15, 8, 10, 2], [7, 7, 7, 4]), stage(0, 0, [15, 9, 12, 0], [7, 7, 7, 0])];
        lifted.pixel_stage_count = 2;
        let bright = split(&lifted).unwrap();
        assert!(bright.lit);
        assert_eq!(bright.taken(&Numbers { m: &lifted, maps: &|_| [0.55; 4], lit: &|_, _| 1.0, vertex: &|_, _| 1.0 }), [0.0; 3], "0.55 - 50/255 is above 0");
        let dark = bright.taken(&Numbers { m: &lifted, maps: &|_| [0.1; 4], lit: &|_, _| 1.0, vertex: &|_, _| 1.0 });
        assert!((dark[0] - (0.1 - 50.0 / 255.0) * (1.0 / SEEN_LIGHT - 1.0)).abs() < 1e-9, "where the picture lifts less than the register takes: {}", dark[0]);
        // A picture taken off a lit picture is the art's own shading: no register is under 0, and nothing is taken.
        let mut shaded = m.clone();
        shaded.registers = [[0; 4]; 4];
        shaded.stages = vec![stage(0, 0, [15, 8, 10, 15], [7, 7, 7, 4]), StageIr { color_op: 1, ..stage(1, 0, [15, 8, 12, 0], [7, 7, 7, 0]) }];
        shaded.pixel_stage_count = 2;
        let maps = |n: u8| if n == 1 { [0.1, 0.3, 0.3, 1.0] } else { [0.55; 4] };
        assert_eq!(split(&shaded).unwrap().taken(&Numbers { m: &shaded, maps: &maps, lit: &|_, _| 1.0, vertex: &|_, _| 1.0 }), [0.0; 3], "what a picture takes off");
        // Good Egg's wood (diskflowerplanet/WoodMat_v): its colour is the mesh's own, its lit alpha is laid over it less 70 of
        // 255 in all three. Its picture, warm, lifts red the most, and that is the wood's own hue.
        let mut wood = m.clone();
        (wood.registers, wood.constants) = ([[28, 8, 8, -70]; 4], [[36, 31, 25, 255]; 4]);
        wood.channels[0] = ChannelIr { enable: 0, material_source: 1, ..Default::default() };
        wood.channels[1] = ChannelIr { enable: 1, light_mask: 4, ..Default::default() };
        wood.stages = vec![stage(0, 0, [14, 2, 10, 15], [4, 6, 5, 1]), stage(0, 0, [15, 0, 8, 1], [7, 7, 7, 0])];
        wood.pixel_stage_count = 2;
        let split_wood = split(&wood).unwrap();
        let wood_inputs = Numbers { m: &wood, maps: &|_| [0.7, 0.2, 0.05, 0.1], lit: &|_, _| 1.0, vertex: &|_, _| 1.0 };
        let without_light = [0, 1, 2].map(|c: usize| split_wood.run(&split_wood.glow[c], &wood_inputs));
        assert!(split_wood.lit && without_light[0] > without_light[2] + 0.05 && without_light[2] < 0.0, "the picture lifts red alone: {without_light:?}");
        assert_eq!(split_wood.taken(&wood_inputs), [0.0; 3], "warm wood keeps its green and blue");
        // A thing no light falls on is shown as it is.
        let mut shown = m.clone();
        shown.channels[0].enable = 0;
        assert_eq!(split(&shown).unwrap().taken(&inputs), [0.0; 3]);
    }

    #[test]
    fn a_mix_by_the_light_keeps_its_lit_end() {
        // lerp(register 0, art, light), then + lerp(constant, 0, lit alpha): a goomba's body and its rim.
        let mut rim = stage(0xFF, 0xFF, [14, 15, 11, 0], [7, 7, 7, 7]);
        rim.color_clamp = 0;
        let mut m = material(vec![stage(0, 0, [2, 8, 10, 15], [7, 7, 7, 7]), rim]);
        m.channels[1] = ChannelIr { enable: 1, light_mask: 1, ..Default::default() };
        let s = split(&m).unwrap();
        assert!(s.shade && s.lit && s.review.is_empty());
        assert!(s.glow.iter().all(|g| g.values().all(|&f| s.arena.value(f) == Some(0.0))), "the shade colour and the rim are no glow");
        assert!((at(&s, &m, &s.base[0], &|_| [0.5; 4]) - 0.5).abs() < 1e-9, "the art whole, the shade colour not taken off it");
        // The other way round, the art shows only where no light falls: kept and listed.
        let m = material(vec![stage(0, 0, [8, 15, 10, 15], [7, 7, 7, 7])]);
        let s = split(&m).unwrap();
        assert_eq!(s.review, BTreeSet::from([Review::ArtInShade]));
        assert!((at(&s, &m, &s.glow[0], &|_| [0.5; 4]) + at(&s, &m, &s.base[0], &|_| [0.5; 4]) - 0.5).abs() < 1e-9);
    }

    #[test]
    fn the_art_is_the_stages_at_full_light_with_their_clamps() {
        // art + light - a half, clamped: the sums give the art to neither part, and where the stage clamps their sum is
        // not what it shows. The art is.
        let m = material(vec![stage(0, 0, [8, 15, 15, 10], [7, 7, 7, 4]), StageIr { color_bias: 2, ..stage(0xFF, 0xFF, [0, 15, 15, 15], [7, 7, 7, 0]) }]);
        let s = split(&m).unwrap();
        let maps = |_: u8| [0.75, 0.25, 0.5, 1.0];
        let inputs = Numbers { m: &m, maps: &maps, lit: &|_, _| 1.0, vertex: &|_, _| 1.0 };
        assert!((s.full.run(s.art[0], &inputs) - (1.0 - 128.0 / 255.0)).abs() < 1e-9, "(0.75 + 1) held to 1, less a half");
        assert!(check_art(&m, &s, 64, 7).unwrap() < 2e-4);
        // No signature hangs on it: its numbers are in an arena of their own.
        let mut other = s.clone();
        other.art[0] = other.full.number(0.125);
        assert_eq!(s.canonical(), other.canonical());
    }

    #[test]
    fn a_register_operand_comes_round_as_on_the_console() {
        assert!((wrapped(-19.0 / 255.0) - 237.0 / 255.0).abs() < 1e-12 && (wrapped(300.0 / 255.0) - 44.0 / 255.0).abs() < 1e-12);
        assert!([0.0, 0.3, 1.0].iter().all(|&v| wrapped(v) == v));
        // The art times a register below nothing.
        let mut m = material(vec![stage(0, 0, [15, 8, 2, 15], [7, 7, 7, 4])]);
        m.registers[0] = [-19, 300, 60, 80];
        let s = split(&m).unwrap();
        let maps = |_: u8| [0.5; 4];
        let inputs = Numbers { m: &m, maps: &maps, lit: &|_, _| 1.0, vertex: &|_, _| 1.0 };
        for (c, want) in [237.0, 44.0, 60.0].into_iter().enumerate() {
            assert!((s.full.run(s.art[c], &inputs) * 255.0 - 0.5 * want).abs() < 1e-9);
        }
        assert!(check_art(&m, &s, 64, 7).unwrap() < 2e-4);
    }

    #[test]
    fn a_reflection_put_back_into_the_art_is_found() {
        let m = material(vec![stage(0, 0, ART, [7, 7, 7, 4]), stage(1, 1, [15, 8, 14, 0], [7, 7, 7, 0])]);
        let mut s = split(&m).unwrap();
        assert_eq!((s.reachable_view(), check_art(&m, &s, 8, 7)), (0, None), "nothing to hold it to: the stages show the reflection");
        let fetch = *s.seen.iter().next().unwrap();
        s.art[2] = s.full.put(Node::Map(fetch));
        assert_eq!(s.reachable_view(), 1);
    }

    #[test]
    fn a_toon_ramp_is_light_taken_at_its_lit_end() {
        let mut m = material(vec![stage(1, 1, [15, 8, 14, 15], [7, 7, 7, 7])]);
        m.coords[1] = CoordIr { kind: 10, source: 32, matrix: NONE };
        let s = split(&m).unwrap();
        assert!(s.lit && s.review.is_empty() && s.reachable_view() == 0);
        assert!((at(&s, &m, &s.base[0], &|_| [0.8; 4]) - 0.8 * 100.0 / 255.0).abs() < 1e-9);
    }

    #[test]
    fn a_view_projected_map_is_the_screen() {
        let mut m = material(vec![stage(1, 1, [15, 15, 15, 8], [7, 7, 7, 7])]);
        m.coords[1] = CoordIr { kind: 0, source: 0, matrix: 0 };
        m.matrices[0].info = 9;
        assert!(split(&m).unwrap().review.contains(&Review::ReadsScreen));
        m.matrices[0].info = 8;
        assert!(split(&m).unwrap().review.is_empty(), "a pattern projected in the world stays on what it falls on");
    }

    #[test]
    fn the_canonical_text_leaves_out_numbers_and_names() {
        let a = material(vec![stage(0, 0, [15, 8, 14, 15], [7, 7, 7, 7])]);
        let mut b = a.clone();
        b.constants[1] = [1, 2, 3, 4];
        b.stages[0].color_constant = 0x0D;
        b.stages[0].map = 1;
        b.name = "other".into();
        let (sa, sb) = (split(&a).unwrap(), split(&b).unwrap());
        assert_eq!(sa.canonical(), sb.canonical());
        assert!(sa.rows().values().all(|&tint| tint), "a colour multiplied in channel by channel is a tint");
        let mut scalar = a.clone();
        scalar.stages[0].color_constant = 0x1C; // the constant's alpha on every channel: a mask
        assert!(split(&scalar).unwrap().rows().values().all(|&tint| !tint));
        assert_ne!(split(&scalar).unwrap().canonical(), sa.canonical());
    }
}
