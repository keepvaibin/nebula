//! The ray tracing tables checked against the whole game: data/rt_census.tsv names every model and material pair a cook
//! of the game classes (from a cook's `nebula-import rt-census` rows), each with its family; the tests here refuse a shipped
//! table that leaves a family's pair as the families say it must not be (a fire being as a metal, a crystal cage's
//! painted highlight drawn while tracing, a waterfall as deep water, a tinted crystal, a glow with no light), a row that
//! names nothing the game has, and a stage the game loads that has no row of its own.
//!
//! The census holds names only (the game's own model and material names, as rt_materials.tsv does); the cook's numbers
//! for each pair stay in the report the census was made from (rt-work/assets/full-material-audit.tsv). The test that
//! reads a whole cook's records (`cargo test -- --ignored the_cooks_census`, NEBULA_RT_CENSUS naming the file
//! `nebula-import rt-census` wrote) checks each family against the cook's own classes and flags.

/// The ice forms of Mario and Luigi (an Ice Flower's): their glass keeps 0.7 of its art's tint, the one exception to
/// clear ice and crystal (0.15 at most), so the player still reads as Mario and Luigi in cyan, not as a clear figure.
pub const ICE_FORMS: [&str; 5] = ["icemario", "iceluigi", "icemariomat", "icemariohandl", "icemariohandr"];

/// The Star Bit crystals (Gusty Garden, Melty Molten, Freezeflame, Good Egg, Bowser Jr.'s fleet): solid coloured
/// crystal, their body keeping CRYSTAL_BODY_TINT of their art's colour as an absorption over the way through them
/// (Beer's law at the row's thickness), so a facet seen through reads the emerald or teal the game draws. At 0.05 kept
/// (and 0.1 by default, held to 0.85 of white) they traced a milky white shell with the Star Bits washed out; at 0.35
/// Gusty Garden's still read pale (saturation 0.51 of the art's, the painted sheen added over it: RTQA-002), so 0.7, as
/// the ice forms keep.
pub const CRYSTAL_BODIES: [&str; 2] = ["crystalbox", "crystalboxbreak"];
pub const CRYSTAL_BODY_TINT: f32 = 0.7;

/// The painted shells the tracer draws as they are, and why: an opaque mirror card is the game's own reflected model
/// (the renderer leaves out only blended layers, and the card is the room's mirror); Twin Falls' mirror sheet is a water
/// surface (traced as the lake); a planet's highlight lines are opaque paint, its art's stripes.
pub const KEPT_SHELLS: [(&str, &str, &str); 6] = [
    ("mirror", "MirrorMat", "an opaque mirror card: the game's mirror shows its reflected model on it"),
    ("mirrorreflectionpeachcastle", "MirrorMat_v", "an opaque mirror card: the castle's reflected model is drawn on it"),
    ("mirrorreflectiontwinfalllake", "MirrorMat_v_x", "the lake's mirror sheet is a water surface: traced as water"),
    ("lavajshapeplanet", "JkonkHighLIghtLine_v", "opaque painted stripes, the planet's art"),
    ("oceanjshapeplanet", "JkonkHighLIghtLine_v", "opaque painted stripes, the planet's art"),
    ("oceanjshapeplanetlow", "JkonkHighLIghtLine_v", "opaque painted stripes, the planet's art"),
];

/// Pairs the fire family names that are no fire, and why: a fire bar's or a flame thrower's body, a flame painted on a
/// machine's side, the Observatory's miniatures of a galaxy (lit by the room, as every miniature), a lava sea a planet
/// holds under water.
pub const NOT_FIRE: [(&str, &str, &str); 14] = [
    ("coinblock", "FireBarCore_Mat_v", "a fire bar's pivot block"),
    ("firebarcore", "FireBarCore_Mat_v", "a fire bar's pivot block (a light by its rt_glow row)"),
    ("minihatenagalaxy", "FireBarCore_Mat_v", "a fire bar's pivot block on an Observatory miniature"),
    ("strongblock", "FireBarCore_Mat_v", "a fire bar's pivot block"),
    ("firepressure", "FirePressure1_v", "a flame thrower's body"),
    ("firepressure", "FirePressure2_v", "a flame thrower's body"),
    ("flippanelframe", "Flame_00_v", "a flame painted on the frame"),
    ("miniflippanelexgalaxy", "Flame_00_v", "a flame painted on an Observatory miniature's frame"),
    ("mechakoopapartsarmright", "Flame_v", "a flame painted on Mecha-Bowser's side"),
    ("mechakoopapartsbody", "Flame_v", "a flame painted on Mecha-Bowser's side"),
    ("mechakoopapartsbodylow", "Flame_v", "a flame painted on Mecha-Bowser's side"),
    ("mechakoopapartsbreast", "Flame_v", "a flame painted on Mecha-Bowser's side"),
    ("minifloaterotakinggalaxy", "SunMat_v", "an Observatory miniature's sun, lit by the room"),
    ("minihellprominencegalaxy", "SunMat_v", "an Observatory miniature's sun, lit by the room"),
];

/// The rt_materials.tsv columns that the record carries and no runtime code reads (rt-contract.md, open items): body
/// (104) and shine (108), the review's intent for a glass's clear share and its sheen; kept, not dead, until the
/// renderer reads or drops them.
pub const RESERVED_COLUMNS: [&str; 2] = ["body", "shine"];

/// The skies of space (no air: rt_stages.tsv's air must be 0 under them) and the dark skies (a sky gain over 1.5 would
/// light a night scene as day).
pub const SPACE_SKIES: [&str; 9] =
    ["VROrbit", "VRDarkSpace", "GalaxySky", "MilkyWaySky", "RockPlanetOrbitSky", "KoopaVS1Sky", "KoopaVS2Sky", "FamicomMarioSky", "ChildRoomSky"];
pub const DARK_SKIES: [&str; 6] = ["PhantomSky", "AuroraSky", "VRDarkSpace", "KoopaVS1Sky", "KoopaVS2Sky", "VRSandwichSun"];

#[cfg(test)]
#[path = "rt_census_tests.rs"]
mod tests;
