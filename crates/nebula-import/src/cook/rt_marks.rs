//! What a model's or a material's name says about how the tracer takes it: one row a name of the disc, read by the whole
//! name (data/rt_marks.tsv). No word is looked for inside a name, so a new name says nothing until it has a row, and what a
//! row says is seen and changed there. A pack's model says the same things in its own tables (pack_tables.rs) or in its
//! glTF material.

use anyhow::{anyhow, bail, Result};
use std::collections::BTreeMap;
use std::sync::OnceLock;

pub const TABLE: &str = include_str!("../../data/rt_marks.tsv");

/// The marks of one name, or of a model's and its material's together (`and`).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Marks(u64);

/// A shadow drawn by hand: a model made to be something's shadow, or a shadow decal among a model's materials.
pub const SHADOW: Marks = Marks(1);
/// Never such a shadow, whatever else is marked so.
pub const NO_SHADOW: Marks = Marks(1 << 1);
/// The game's second draw of a glow, an Observatory miniature or a picture of a far place: no light of its own.
pub const COPY: Marks = Marks(1 << 2);
/// A sky's model.
pub const SKY: Marks = Marks(1 << 3);
/// Lava or a sun's surface: it shines of itself.
pub const LAVA: Marks = Marks(1 << 4);
/// An eye, and another part of a face.
pub const EYE: Marks = Marks(1 << 5);
pub const FACE: Marks = Marks(1 << 6);
/// What lies under a painted sheen.
pub const OVER_ICE: Marks = Marks(1 << 7);
pub const OVER_GLASS: Marks = Marks(1 << 8);
pub const OVER_CRYSTAL: Marks = Marks(1 << 9);
/// A clear material that is ice or crystal; glass without a mark.
pub const ICE: Marks = Marks(1 << 10);
pub const CRYSTAL: Marks = Marks(1 << 11);
/// An added layer that is light, not a painted sheen.
pub const GLOWS: Marks = Marks(1 << 12);
/// Falling water, leaves, a cloud: light comes through them.
pub const FALL: Marks = Marks(1 << 13);
pub const LEAVES: Marks = Marks(1 << 14);
pub const CLOUD: Marks = Marks(1 << 15);
/// A being's part that is metal, and a metal under coloured paint.
pub const METAL: Marks = Marks(1 << 16);
pub const PAINT: Marks = Marks(1 << 17);
/// The Observatory's: the game fades its paint by a register less one half while its light is away.
pub const FADES: Marks = Marks(1 << 32);
/// Level ground whose own normals lean at its rims (model_write.rs MESH_LEVEL): on the model and on the material, both.
pub const LEVEL: Marks = Marks(1 << 33);

/// The kinds of light: the word of rt_glow.tsv's `class:` rows and the luminance (candela a square metre) without one.
pub const LIGHTS: [(&str, f32); 6] = [("lava", 300.0), ("electric", 600.0), ("fire", 400.0), ("crystal", 40.0), ("lamp", 250.0), ("star", 200.0)];
/// A light with no kind.
pub const PLAIN_LIGHT: (&str, f32) = ("glow", 150.0);
const LIGHT_AT: u32 = 18;
const METAL_AT: u32 = 24;

const WORDS: [(&str, Marks); 20] = [
    ("shadow", SHADOW),
    ("no-shadow", NO_SHADOW),
    ("copy", COPY),
    ("sky", SKY),
    ("lava", LAVA),
    ("eye", EYE),
    ("face", FACE),
    ("over-ice", OVER_ICE),
    ("over-glass", OVER_GLASS),
    ("over-crystal", OVER_CRYSTAL),
    ("ice", ICE),
    ("crystal", CRYSTAL),
    ("glows", GLOWS),
    ("fall", FALL),
    ("leaves", LEAVES),
    ("cloud", CLOUD),
    ("metal", METAL),
    ("paint", PAINT),
    ("fades", FADES),
    ("level", LEVEL),
];

impl Marks {
    /// Whether any of `these` is marked.
    pub fn has(self, these: Marks) -> bool {
        self.0 & these.0 != 0
    }

    pub const fn and(self, other: Marks) -> Marks {
        Marks(self.0 | other.0)
    }

    /// The kind of light it gives, if its row says one.
    pub fn light(self) -> Option<(&'static str, f32)> {
        (0..LIGHTS.len()).find(|&i| self.0 & (1 << (LIGHT_AT + i as u32)) != 0).map(|i| LIGHTS[i])
    }

    /// The kind of metal its row says, as hit_record.rs METAL_KINDS counts them from 1; 0 none.
    pub fn metal(self) -> u8 {
        (0..super::hit_record::METAL_KINDS.len()).find(|&i| self.0 & (1 << (METAL_AT + i as u32)) != 0).map_or(0, |i| i as u8 + 1)
    }

    fn of_word(word: &str) -> Option<Marks> {
        if let Some(light) = word.strip_prefix("light:") {
            return LIGHTS.iter().position(|l| l.0 == light).map(|i| Marks(1 << (LIGHT_AT + i as u32)));
        }
        if let Some(metal) = word.strip_prefix("of:") {
            return super::hit_record::METAL_KINDS.iter().position(|m| m.0 == metal).map(|i| Marks(1 << (METAL_AT + i as u32)));
        }
        WORDS.iter().find(|w| w.0 == word).map(|w| w.1)
    }
}

/// The table, by the kind of name and the name in lower case.
#[derive(Debug, Default)]
pub struct MarksTable {
    models: BTreeMap<String, Marks>,
    materials: BTreeMap<String, Marks>,
}

impl MarksTable {
    /// A row a name, sorted: `model` or `material`, the name in lower case, its marks with a space between them.
    pub fn parse(text: &str) -> Result<MarksTable> {
        let mut table = MarksTable::default();
        for (n, line) in text.lines().enumerate().filter(|(_, l)| !l.trim().is_empty() && !l.starts_with('#')) {
            let n = n + 1;
            let cells: Vec<&str> = line.split('\t').collect();
            let &[kind, name, words] = cells.as_slice() else { bail!("rt_marks.tsv line {n}: {} cells, not 3", cells.len()) };
            let rows = match kind {
                "model" => &mut table.models,
                "material" => &mut table.materials,
                _ => bail!("rt_marks.tsv line {n}: `{kind}` is neither model nor material"),
            };
            if name.is_empty() || name != name.to_ascii_lowercase() {
                bail!("rt_marks.tsv line {n}: the name `{name}` is not in lower case");
            }
            if rows.last_key_value().is_some_and(|(last, _)| last.as_str() >= name) {
                bail!("rt_marks.tsv line {n}: `{name}` stands twice or out of order");
            }
            let mut marks = Marks::default();
            for word in words.split(' ') {
                let mark = Marks::of_word(word).ok_or_else(|| anyhow!("rt_marks.tsv line {n}: no mark is called `{word}`"))?;
                if marks.has(mark) {
                    bail!("rt_marks.tsv line {n}: `{word}` stands twice");
                }
                marks = marks.and(mark);
            }
            rows.insert(name.to_string(), marks);
        }
        Ok(table)
    }

    fn of(rows: &BTreeMap<String, Marks>, name: &str) -> Marks {
        rows.get(name).or_else(|| rows.get(&name.to_ascii_lowercase())).copied().unwrap_or_default()
    }

    /// A model's marks by its file's name, with or without its ending.
    pub fn model(&self, file: &str) -> Marks {
        Self::of(&self.models, file.split('.').next().unwrap_or(file))
    }

    pub fn material(&self, name: &str) -> Marks {
        Self::of(&self.materials, name)
    }
}

fn shipped() -> &'static MarksTable {
    static SHIPPED: OnceLock<MarksTable> = OnceLock::new();
    SHIPPED.get_or_init(|| MarksTable::parse(TABLE).expect("data/rt_marks.tsv (a test reads it)"))
}

pub fn model(file: &str) -> Marks {
    shipped().model(file)
}

pub fn material(name: &str) -> Marks {
    shipped().material(name)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_shipped_table_reads_and_a_name_is_read_whole() {
        let table = MarksTable::parse(TABLE).unwrap();
        assert!(table.models.len() > 400 && table.materials.len() > 600, "{} {}", table.models.len(), table.materials.len());
        assert!(material("LavaMat_v").has(LAVA) && model("JumpBeamerBeamShadow.bdl").has(SHADOW));
        assert_eq!(material("LavaMat_v").light(), Some(LIGHTS[0]));
        assert_eq!(super::super::hit_record::METAL_KINDS[usize::from(material("FixIronGold_v").metal()) - 1].0, "gold");
        // Nothing is looked for inside a name.
        for name in ["LavaMat_v_new", "MyLava", "xLavaMat_v", "lavamat_", ""] {
            assert_eq!(material(name), Marks::default(), "{name}");
        }
        assert_eq!(model("MyShadow"), Marks::default());
        // A model's row is no material's.
        assert_eq!(material("jumpbeamerbeamshadow"), Marks::default());
    }

    #[test]
    fn a_faulty_row_is_refused() {
        let refused = |text: &str, said: &str| {
            let why = MarksTable::parse(text).unwrap_err().to_string();
            assert!(why.contains(said), "{why}");
        };
        refused("# names\nmaterial\tlava_v\n", "line 2: 2 cells");
        refused("texture\tlava_v\tlava\n", "neither model nor material");
        refused("material\tLava_v\tlava\n", "not in lower case");
        refused("material\tlava_v\tmagma\n", "no mark is called `magma`");
        refused("material\tlava_v\tlight:moon\n", "no mark is called `light:moon`");
        refused("material\tlava_v\tof:tin\n", "no mark is called `of:tin`");
        refused("material\tlava_v\t\n", "no mark is called ``");
        refused("material\tlava_v\tlava lava\n", "`lava` stands twice");
        refused("material\tlava_v\tlava\nmaterial\tlava_v\tlava\n", "twice or out of order");
        refused("material\tlava_v\tlava\nmaterial\teye_v\teye\n", "twice or out of order");
        // A model and a material of one name are two rows.
        assert!(MarksTable::parse("material\tice\tice\nmodel\tice\tover-ice\n").is_ok());
    }

    #[test]
    fn every_mark_has_a_bit_of_its_own() {
        let words = WORDS.iter().map(|w| w.0.to_string());
        let lights = LIGHTS.iter().map(|l| format!("light:{}", l.0));
        let metals = super::super::hit_record::METAL_KINDS.iter().map(|m| format!("of:{}", m.0));
        let all: Vec<Marks> = words.chain(lights).chain(metals).map(|w| Marks::of_word(&w).unwrap()).collect();
        let sum = all.iter().fold(Marks::default(), |sum, &m| {
            assert!(m.0.is_power_of_two() && !sum.has(m));
            sum.and(m)
        });
        assert_eq!(sum.0.count_ones() as usize, all.len());
    }
}
