// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! How strongly a thing glows is said once: by its glow, a row of rt_glow.tsv or its kind's (hit_record.rs glow_with_rule). That
//! number is the light it gives. What its own face shows, to the eye and in every mirror, is worked out of it here and written to
//! the surface record: a flame is as bright as the light it throws, and nothing glows that no lamp stands for. Two tables said the
//! two before (rt_glow.tsv, and substances.tsv's emission range): 100 uses lit the room and were dark, 292 glowed and lit nothing.
//!
//! Light as a camera's exposure takes it (Lagarde and de Rousiers, "Moving Frostbite to Physically Based Rendering 3.0", 4.8): a
//! source is a luminance on its face and an intensity to what is about it, one from the other by the face's size. A stage's white
//! is WHITE_CD here; the renderer shows a record's emission as that share of the stage's own white, in the dark of space as on a beach.
//!
//! Not here: a lava with a picture of its own (Thick), and the light of a glowing line (rt_strand.hlsli).

use super::hit_record::Class;
use super::materials_table::{Family, Substance, Surface, Transport};

/// What white paper gives under the stage's light, in a record's cd/m2 (substances.tsv).
pub const WHITE_CD: f32 = 100.0;
/// The most a source's face is shown at, over white, and what lava is shown at (rt_thick_lava.hlsli kLavaShown): past it the
/// display's curve makes every colour one pale tone.
pub const SOURCE_MOST: f32 = 3.0;
/// The most a lit body shows of a light inside it, over white (rt_census.rs TIER_C_GLOW_SHARE): its shape and its colour stay.
pub const BODY_MOST: f32 = 0.5;
/// Square units of the game in a square metre.
const UNITS2: f64 = 1.0e4;

/// What a use is made of, as far as its glow asks: its substance's family, and the most light that substance may have.
#[derive(Clone, Copy, Debug)]
pub struct Kin {
    pub family: Family,
    pub top: f32,
}

impl Kin {
    pub fn of(substance: &Substance) -> Kin {
        Kin { family: substance.family, top: substance.emission[1] }
    }
}

/// What a use's face is to the light it gives.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Face {
    /// A flame, a bulb, a screen, a star: the light comes from this face.
    Source,
    /// A body lit from inside: a Luma, a mushroom, a chip, a frozen Mario.
    Body,
    /// What only holds a light: stone, wood, cloth and metal do not glow, and through a clear body its light is seen.
    Holder,
    /// A sprite, a spark, a beam's skin: the game draws it over the finished picture, where it is white at most.
    Blended,
    /// Its glow is another rule's (lava's own picture).
    Own,
}

pub fn face(kin: Kin, class: Class, s: &Surface) -> Face {
    let family = kin.family;
    if s.thick.is_some() || matches!(family, Family::None | Family::Sky | Family::Mark) {
        return Face::Own;
    }
    if s.cover >= 2 {
        return Face::Blended;
    }
    // (A substance whose light ends under white, a Luma's, is a soft body by its own row.)
    if matches!(family, Family::Lava | Family::Star | Family::Light) && kin.top >= WHITE_CD {
        return Face::Source;
    }
    // (What the eye sees by the game's own picture holds nothing: that picture is its light.)
    if matches!(class, Class::Emissive | Class::Painted) {
        return Face::Body;
    }
    let holds = matches!(family, Family::Metal | Family::Stone | Family::Earth | Family::Wood | Family::Leaf | Family::Cloth | Family::Hair | Family::Fur);
    if holds || s.metalness > 0.0 || s.transport != Transport::Opaque {
        return Face::Holder;
    }
    Face::Body
}

/// The luminance of a face, cd/m2, whose glow is `strength` (above 0 candela, under 0 a luminance) and whose mesh is `area` square
/// units: seen from any side a closed body shows a quarter of its surface on average (Cauchy).
pub fn luminance(strength: f32, area: f64) -> f32 {
    if strength <= 0.0 {
        return -strength;
    }
    (4.0 * f64::from(strength) / (area / UNITS2).max(1.0e-4)) as f32
}

/// What a use shows of its own light, over white: `given` what its record says so far, over white.
pub fn shown(face: Face, class: Class, strength: f32, area: f64, given: f32) -> f32 {
    let bright = luminance(strength, area) / WHITE_CD;
    match face {
        Face::Own | Face::Holder => given,
        Face::Blended => given.min(1.0),
        Face::Source if strength != 0.0 => bright.clamp(1.0, SOURCE_MOST),
        // The eye sees the game's picture of a painted or an unlit thing whole, at white: so do the mirrors.
        _ if matches!(class, Class::Emissive | Class::Painted) && (strength != 0.0 || given > 0.0) => 1.0,
        // Its light, held so that its shape stays, and no less than a row of its own asks (a ? block, hot veins in a rock).
        Face::Body if strength != 0.0 => bright.min(BODY_MOST).max(given.min(1.0)),
        _ => given.min(1.0),
    }
}

/// Lays it on the record: white, for the tracer takes a record's light times its art (surface_record.hlsli pbr_light_is_art), but
/// for a row's own hue, which keeps its proportions.
pub fn lay(s: &mut Surface, kin: Kin, class: Class, strength: f32, area: f64) {
    let most = s.emission.into_iter().fold(0.0, f32::max);
    let now = shown(face(kin, class, s), class, strength, area, most / WHITE_CD) * WHITE_CD;
    s.emission = if most > 0.0 { s.emission.map(|v| v * now / most) } else { [now; 3] };
}

/// What is wrong with a use's glow, None where its face and its light agree.
pub fn fault(s: &Surface, kin: Kin, class: Class, strength: f32) -> Option<String> {
    let most = s.emission.into_iter().fold(0.0, f32::max) / WHITE_CD;
    match face(kin, class, s) {
        Face::Own | Face::Holder => None,
        Face::Blended if most > 1.01 => Some(format!("shows {most:.2} of white in a mirror and is drawn at white at most")),
        Face::Source if strength != 0.0 && most < 0.99 => Some(format!("lights what is about it by {strength} and shows {most:.2} of white")),
        Face::Body if strength != 0.0 && most <= 0.0 => Some(format!("lights what is about it by {strength} and is dark itself")),
        _ if strength == 0.0 && most > 1.01 => Some(format!("shows {most:.2} of white and is in no lamp list")),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const LIGHT: Kin = Kin { family: Family::Light, top: 400.0 };
    fn kin(family: Family) -> Kin {
        Kin { family, top: 0.0 }
    }
    fn surface(emission: f32) -> Surface {
        Surface { emission: [emission; 3], ..Surface::default() }
    }

    #[test]
    fn a_flame_is_as_bright_as_the_light_it_gives() {
        // Rosalina's bedroom flame: 400 candela from a flame of 0.09 square metres, a gold record with no light of its own.
        let mut flame = surface(0.0);
        assert!(fault(&flame, LIGHT, Class::Painted, 400.0).is_some(), "a light with a dark face is refused");
        lay(&mut flame, LIGHT, Class::Painted, 400.0, 900.0);
        assert_eq!(flame.emission, [WHITE_CD * SOURCE_MOST; 3]);
        assert_eq!(fault(&flame, LIGHT, Class::Painted, 400.0), None);
        // A town's window by its luminance, and a wide dim lamp, which is never under the game's own picture of it.
        let mut window = surface(1000.0);
        lay(&mut window, LIGHT, Class::Gloss, -150.0, 1.0e6);
        assert_eq!(window.emission, [150.0; 3]);
        lay(&mut window, LIGHT, Class::Gloss, 80.0, 1.0e6);
        assert_eq!(window.emission, [WHITE_CD; 3]);
    }

    #[test]
    fn what_no_lamp_stands_for_shows_no_more_than_white() {
        let mut lamp = surface(1000.0);
        assert!(fault(&lamp, LIGHT, Class::Gloss, 0.0).is_some(), "a glow in no lamp list is refused");
        lay(&mut lamp, LIGHT, Class::Gloss, 0.0, 100.0);
        assert_eq!((lamp.emission, fault(&lamp, LIGHT, Class::Gloss, 0.0)), ([WHITE_CD; 3], None));
        // A dimmer one stays as dim, but where the eye sees the game's picture whole; a row's hue stays its own.
        let (mut eye, mut sign) = (surface(45.0), surface(45.0));
        lay(&mut eye, LIGHT, Class::Gloss, 0.0, 100.0);
        lay(&mut sign, LIGHT, Class::Painted, 0.0, 100.0);
        assert_eq!((eye.emission, sign.emission), ([45.0; 3], [WHITE_CD; 3]));
        let mut hot = Surface { emission: [400.0, 200.0, 40.0], ..Surface::default() };
        lay(&mut hot, LIGHT, Class::Gloss, 0.0, 100.0);
        assert_eq!(hot.emission, [100.0, 50.0, 10.0]);
        // A fence's sparks: 30 candela a metre from its line, and white at most in a mirror, as the eye sees them.
        let mut sparks = Surface { cover: 3, ..surface(2000.0) };
        assert!(fault(&sparks, LIGHT, Class::Emissive, 30.0).is_some(), "a sprite brighter in a mirror than to the eye is refused");
        lay(&mut sparks, LIGHT, Class::Emissive, 30.0, 1.0e4);
        assert_eq!((sparks.emission, fault(&sparks, LIGHT, Class::Emissive, 30.0)), ([WHITE_CD; 3], None));
    }

    #[test]
    fn a_body_keeps_its_shape_and_a_holder_stays_as_it_is() {
        let mut mushroom = surface(0.0);
        assert!(fault(&mushroom, kin(Family::Food), Class::Gloss, 60.0).is_some(), "a dark lit body is refused");
        lay(&mut mushroom, kin(Family::Food), Class::Gloss, 60.0, 3.0e4);
        assert_eq!(mushroom.emission, [WHITE_CD * BODY_MOST; 3]);
        // A Luma is a light by its family and a soft body by its row; a row's own veins stay as bright as it asks; painted petals are whole.
        let mut luma = surface(40.0);
        lay(&mut luma, Kin { family: Family::Star, top: 40.0 }, Class::Gloss, 700.0, 3.0e4);
        let (mut veins, mut petal) = (surface(100.0), surface(0.0));
        lay(&mut veins, kin(Family::Shell), Class::Gloss, 1000.0, 1.0e8);
        lay(&mut petal, kin(Family::Leaf), Class::Painted, 50.0, 900.0);
        assert_eq!((luma.emission, veins.emission, petal.emission), ([50.0; 3], [100.0; 3], [100.0; 3]));
        // A candlestick under a flame the game draws as an effect, a coin whose row gives its gold a glow, a Star Bit.
        for (family, s) in [
            (Family::Stone, surface(0.0)),
            (Family::Metal, Surface { metalness: 1.0, ..surface(50.0) }),
            (Family::Gem, Surface { transport: Transport::Solid, ..surface(0.0) }),
        ] {
            let mut after = s.clone();
            lay(&mut after, kin(family), Class::Gloss, 150.0, 1.0e4);
            assert_eq!((after.emission, fault(&after, kin(family), Class::Gloss, 150.0)), (s.emission, None), "{family:?}");
        }
    }
}
