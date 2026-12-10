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

/// The rt_materials.tsv columns few rows set: body (104, the share of a glass that is its art's body, not clear) and
/// shine (108, a clear thing's sheen). The renderer reads both (rt_shade.hlsli); the test keeps them in the header.
pub const RESERVED_COLUMNS: [&str; 2] = ["body", "shine"];

// The universal families (owner 12-09). Every member of a family is held to its recipe by one rt_materials.tsv row
// (rt_census_tests.rs, tests 8 to 15); a pattern's trailing `*` takes the names that begin so, a trailing `?` one more
// character, a leading `*` the names that end so.

/// One family's recipe: the cells each member's row must hold (None: the cook's own reading stands).
pub struct Recipe {
    pub class: &'static str,
    pub roughness: Option<f32>,
    pub ior: Option<f32>,
    pub tint_keep: Option<f32>,
    pub body: Option<f32>,
}

/// Crystal: clear refractive crystal, as a cut gem. ior 1.78, roughness 0.015 (a crisp mirror), no body (all clear: a
/// body made the cages milky), 0.35 of the art's hue through it (its emerald, teal or gold, not neon paint), never
/// drawn by the game over the traced picture (no raster sheen). One recipe for every crystal of the game: the cages and
/// boxes (whole and breaking), the Crystal Switch, the Comet Observatory's jewels, Space Junk's crystals, the Power
/// Star's and Grand Star's clear shells, Kamek's wand jewel and the Observatory's crystal backs.
pub const CRYSTAL: Recipe = Recipe { class: "glass", roughness: Some(0.015), ior: Some(1.78), tint_keep: Some(0.35), body: Some(0.0) };
pub const CRYSTAL_BODIES: [(&str, &str); 23] = [
    ("crystalcage*", "IndTex*"),
    ("crystalcage*", "CrackMat*"),
    ("crystalbox*", "IndTex*"),
    ("starduststartplanet", "CryA_v"),
    ("assemblyblockplanet", "CryA_v"),
    ("assemblyblockplanet", "CryB_v"),
    ("assemblyblockparts?", "crystal_v"),
    ("assemblyblockpartstimera", "crystal_v"),
    ("tshapeplanet", "crystal_v"),
    ("crystalswitch", "lambert*"),
    ("astrobasecenter*", "jewelry*"),
    ("astrodomeentrance*", "jewelry*"),
    ("ministardustgalaxy", "*crystal_v"),
    ("powerstar", "Empty"),
    ("grandstar", "GrandStarEmpty"),
    ("capsulecage", "CrystalBackFace*"),
    ("heavensdoorinsidecage", "CrystalBackFace*"),
    ("heavensdoorinsideplanetpartsa", "CrystalBackFace*"),
    ("heavensdoormiddlerotatepartsb", "CrystalBackFace*"),
    ("astrodecoratepartsa", "CrystalBackFace*"),
    ("astrodecoratepartsgeara", "CrystalBackFace*"),
    ("bosskameck", "StickJewelIndTex_v"),
    ("spinningbox", "lambert15"),
];
/// The crystal family's painted layers, left out while tracing (traced hidden, never raster): its sheen shells
/// (HiLightMat*, CrystalFaceMat*: the traced Fresnel mirror instead), its dust, and Space Junk's screen warp.
pub const CRYSTAL_SHELLS: [(&str, &str); 11] = [
    ("crystalcage*", "HiLightMat*"),
    ("crystalbox*", "HiLightMat*"),
    ("crystalcage*", "DustMat*"),
    ("capsulecage", "CrystalFaceMat*"),
    ("heavensdoorinsidecage", "CrystalFaceMat*"),
    ("heavensdoorinsideplanetpartsa", "CrystalFaceMat*"),
    ("heavensdoormiddlerotatepartsb", "CrystalFaceMat*"),
    ("astrodecoratepartsa", "CrystalFaceMat*"),
    ("astrodecoratepartsgeara", "CrystalFaceMat*"),
    ("bosskameck", "StickJewelHiLightMat_v"),
    ("starduststartplanet", "CryB_v"),
];

/// Ice: clear ice, ior 1.31, roughness 0.03 (a sharp traced reflection: Mario upright over it, inverted in it), 0.7 of
/// its art's tint (the Wii's cyan 0.3 clearer) and a 0.3 frost body (the floor reads as ice, not as a window onto the
/// aurora under it). Freezeflame's lake, Ice Mountain, the ice steps and every ice floor; the game's painted mirror view
/// over the ice is left out (ICE_SHELLS), its frost cracks kept (ICE_CRACKS). The Ice Flower's forms (ICE_FORMS) and
/// the ice beings are not floors.
pub const ICE: Recipe = Recipe { class: "glass", roughness: Some(0.03), ior: Some(1.31), tint_keep: Some(0.7), body: Some(0.3) };
pub const ICE_FLOORS: [(&str, &str); 20] = [
    ("iceringiceplanet", "FaceMat"),
    ("icesliproad", "FaceMat"),
    ("icecannonplanet", "FaceMat"),
    ("icemountainplanet", "AIceBack01_v"),
    ("icemountainplanet", "Hyouga03_v"),
    ("icemountainplanet", "Ice01_v"),
    ("icemountainseesawslip?", "BIceBack01_v"),
    ("iceringfireplanet", "Ice_01_v"),
    ("iceringfireplanet", "MeltIce_v"),
    ("icelavaislandicemovablestepa", "Hyouga_v"),
    ("icelavaislandicemovablestepa", "Ice01_v"),
    ("icewaterupdownplanet", "Hyouga03_v"),
    ("icestep", "IceStep01_Mat"),
    ("icestepnoslip", "IceStepNoSlip_Mat"),
    ("astrorotatestep?", "Ice_v"),
    ("assemblyblockpartsice?", "IceFaceMat_v"),
    ("smallmazeplanet", "IceMat"),
    ("smallmazeplanetlow", "IceMat"),
    ("tshapeplanetlow", "MaterialCode:Ice_v"),
    ("miniicevolcanogalaxy", "Ice1_v"),
];
pub const ICE_SHELLS: [(&str, &str); 5] = [
    ("iceringiceplanet", "BackFaceMat"),
    ("icesliproad", "BackFaceMat"),
    ("icecannonplanet", "BackFaceMat"),
    ("icemountainseesawslipa", "DIceFace01_v"),
    ("assemblyblockpartsice?", "IceBackFaceMat_v"),
];
pub const ICE_CRACKS: [(&str, &str); 5] = [
    ("iceringiceplanet", "CrackMat_v"),
    ("icesliproad", "CrackMat_v"),
    ("icecannonplanet", "CrackMat_v"),
    ("icemountainplanet", "BIceCrack01_v"),
    ("icemountainseesawslip?", "CIceCrack01_v"),
];

/// Glass spheres and domes (Rolling Gizmo's Star Ball the reference; the owner over RTQA-013): clear crisp glass, ior
/// 1.5, roughness 0.015, a light 0.15 tint, no body: sharp reflections of the sky and starfield, what is inside seen
/// through. Space Junk's pull-star bubbles and the UFO's dome, Good Egg's capsule, the Observatory's machine dome. Their
/// painted inside and rim glow are left out (SPHERE_SHELLS): no opaque or cloudy shell.
pub const SPHERE: Recipe = Recipe { class: "glass", roughness: Some(0.015), ior: Some(1.5), tint_keep: Some(0.15), body: Some(0.0) };
pub const SPHERES: [(&str, &str); 6] = [
    ("tamakoro", "Empty"),
    ("bluestarcupsuleplanet", "FaceMat_v"),
    ("ufobluestarcupsule", "FaceMat"),
    ("reversegravitytowerplanet", "IceMat_v"),
    ("reversegravitytowerplanetlow", "IceMat_v"),
    ("astrodomeentrancemachine", "mekadome1_v"),
];
pub const SPHERE_SHELLS: [(&str, &str); 3] =
    [("bluestarcupsuleplanet", "BackMat_v"), ("bluestarcupsuleplanet", "HaloMat_v_x"), ("ufobluestarcupsule", "BackMat")];

/// Tier A, bare polished metal: metal 1, roughness TIER_A_ROUGHNESS (a real traced mirror, never a chalky one). Every
/// row of class metal is Tier A; these the owner named, each with its metal kind and the de-baking that takes the
/// Wii's baked light out (debake_audit.rs OWNER_DEBAKE): Space Junk's start platform and assembly planet, and
/// Loopdeeswoop's two gold spheres on its gate.
pub const TIER_A_ROUGHNESS: (f32, f32) = (0.10, 0.28);
pub const TIER_A: [(&str, &str, Option<u8>, Option<f64>); 5] = [
    ("starduststartplanet", "MetalC_v", Some(255), Some(1.0)),
    ("starduststartplanet", "MetalE_v", Some(255), Some(1.0)),
    ("assemblyblockplanet", "MetalC_v", Some(255), Some(1.0)),
    ("assemblyblockplanet", "MetalE_v", Some(255), Some(1.0)),
    ("surfingracemaingate", "lambert19_v", Some(1), None),
];

/// Tier B, painted or weathered metal: a satin coat over its art (gloss, metal 0, roughness in TIER_B_ROUGHNESS), its
/// art's own colour and program (hit_record::review_unmetal), never a metal mirror that goes black over dark space.
/// Space Junk's panels and bolts, Buoy Base, Megaleg, the pipes, the Koopa shells, the Topmen's
/// bodies (their eyes a small gloss), the flip panels, the fleet's hulls.
pub const TIER_B: Recipe = Recipe { class: "gloss", roughness: Some(0.32), ior: None, tint_keep: None, body: None };
pub const TIER_B_ROUGHNESS: (f32, f32) = (0.22, 0.42);
pub const TIER_B_MEMBERS: [(&str, &str); 56] = [
    ("starduststartplanet", "MetalA_v"),
    ("starduststartplanet", "whitenut_v"),
    ("assemblyblockplanet", "MetalA_v"),
    ("assemblyblockplanet", "whitenut_v"),
    ("floaterlandparts?", "meisaiwall_v"),
    ("floaterlandparts?", "conclito_v"),
    ("floaterlandplanet", "akasabiwall_v"),
    ("floaterlandplanet", "azukiwall_v"),
    ("floaterlandplanet", "meisaiwall_v"),
    ("floaterlandplanet", "redtekkotu_v"),
    ("floaterlandplanet", "whiteneji_v"),
    ("floaterlandplanet", "uradai_v"),
    ("floaterlandplanet", "TochkaMat_v"),
    ("floaterlandplanet", "KillerGunnerMat_v"),
    ("floaterlandplanet", "pasted__conclito_v"),
    ("floaterlandplanetlow", "TochkaMat_lod_v"),
    ("floaterlandplanetlow", "akasabiwall_lod_v"),
    ("floaterlandplanetlow", "azukiwall_lod_v"),
    ("floaterlandplanetlow", "conclito_lod_v"),
    ("floaterlandplanetlow", "meisaiwall_lod_v"),
    ("floaterlandplanetlow", "redtekkotu_lod_v"),
    ("tripod*", "FixIron*"),
    ("tripod*", "Iron*"),
    ("tripod*", "MetalBody*"),
    ("tripod*", "ShellMetal*"),
    ("minitrileglv1galaxy", "FixIron*"),
    ("minitrileglv1galaxy", "Iron*"),
    ("minitrileglv1galaxy", "MetalBody*"),
    ("earthenpipe", "EarthenPipeMat_v*"),
    ("waterroadcaveplanet", "dokan1_v"),
    ("koura", "koura_1_v"),
    ("kourashine", "koura_1_v"),
    ("flippanel", "Metal_v"),
    ("flippanelplaneta", "Metal_v"),
    ("flippanelreverse", "Metal_v"),
    ("miniflippanelexgalaxy", "Metal_v"),
    ("battleshipmoveparts?", "metalfloor_v"),
    ("battleshipmoveparts?", "moveA_metal_v"),
    ("kameckship", "Metal_v"),
    ("lavablackufo*", "BurnMetal"),
    ("minibattleshipgalaxy", "darkmetal_v"),
    ("minibattleshipgalaxy", "lambert1"),
    ("wormeatenplanet", "AppleMat_RedB_v"),
    ("tetukuri", "Body1"),
    ("tetukuri", "Face"),
    ("tetukuri", "FaceColor"),
    ("tetukuri", "Foot"),
    ("tetukuri", "Mayu"),
    ("tetukuri", "Tooth"),
    ("electricbazooka*", "WaterBazooka*"),
    ("electricbazookabreak", "WBCapsuleFrame_Mat_v"),
    ("heavensdoor*", "ElectricPartsMat_v"),
    ("icewaterupdownplanet", "Amarb01L_v"),
    ("icewaterupdownplanet", "Surface_093_C_v"),
    ("icemountainplanet", "marb02L_v"),
    ("warppod", "LensMat"),
];

/// Tier C, hero collectibles: a bright glossy coat in the gold or purple the game paints them (gloss, metal 0, metal
/// kind art: hit_record::coat_in_its_sheen, at least COAT_LEAST bright), their art kept, a mild glow of their own
/// (emission, with their rt_glow row a light) so they gleam in space and in shade. Coins, purple coins, the
/// ?-coin, the Koopa plate coin, Launch Stars and Sling Stars, ? blocks, the Power Star's gold.
pub const TIER_C: Recipe = Recipe { class: "gloss", roughness: Some(0.15), ior: None, tint_keep: None, body: None };
pub const TIER_C_MEMBERS: [(&str, &str); 7] = [
    ("coin", "lambert3_v"),
    ("purplecoin", "lambert3_v"),
    ("questioncoin", "lambert*"),
    ("koopaplatecoin", "MetalMat_v*"),
    ("superspindriver", "lambert2_v*"),
    ("spindriver", "SpinDriverMat"),
    ("itemblock", "ItemBlock"),
];
/// Tier C whose colour is its program's (a Power Star's gold, green, red or bronze from the game's live colour
/// registers): the same coat and glow, no metal kind, so its art and program are kept (hit_record::review_unmetal). As
/// a metal over its painted reflection Good Egg's capsule star (foostar) traced pink, its red base with no program.
pub const TIER_C_PROGRAM: [(&str, &str); 2] = [("powerstar", "FooMat"), ("foostar", "lambert2_v*")];

/// Lumas and Polari: soft and matte (dielectric, roughness in SOFT_ROUGHNESS, metal 0), never a mirror or a coat.
pub const SOFT: Recipe = Recipe { class: "dielectric", roughness: Some(0.8), ior: None, tint_keep: None, body: None };
pub const SOFT_ROUGHNESS: (f32, f32) = (0.75, 0.85);
pub const SOFT_BEINGS: [(&str, &str); 10] = [
    ("butler", "Body1_v"),
    ("tico", "Body1_v"),
    ("ticobaby", "Body1_v"),
    ("ticojii", "Body1_v"),
    ("ticolow", "Body1_v"),
    ("ticomiddle", "Body1_v"),
    ("ticocomet", "Body_v*"),
    ("ticofat", "Body_v*"),
    ("ticoshop", "Body_v*"),
    ("straytico", "FooMat"),
];
/// The most a character's art is de-baked (rt_materials.tsv's debake): more and its colours trace pale (the Goombas at
/// 0.5).
pub const CHARACTER_DEBAKE_MOST: f64 = 0.3;
/// The characters (model names that begin so) whose art is held to CHARACTER_DEBAKE_MOST: Goombas, penguins, Toads,
/// crabs, Rosalina, Lumas, Polari, the Honey Queen, Thwomps.
pub const CHARACTERS: [&str; 10] = ["kuribo", "penguin", "kinopio", "kani", "rosetta", "tico", "butler", "straytico", "honeyqueen", "dossun"];
/// The census's character family's pairs that are metal, and why (the census names a family by its model's look: a
/// planet's spikes can fall in it).
pub const CHARACTER_METALS: [(&str, &str, &str); 1] =
    [("teresamansionplaneta", "Toge_v", "Boo's Boneyard planet's spikes: bare metal (RTQA-023, Tier A), not a character")];

/// Shimmer: honey a liquid-gold luster (gloss, roughness at most 0.12); Sweet Sweet's candy glossy (at most 0.2);
/// Bonefin's volcano lava self-lit orange-red with its light spilling warm on the rock (LAVA_GLOWS); Good Egg's
/// capsule lamps accents, at most ACCENT_LAMP_MOST candela each.
pub const HONEY: [(&str, &str); 3] = [("beewallclimbplanet*", "honey*"), ("foresthomeplanet", "honey*"), ("honeyqueenplanet*", "honey*")];
pub const CANDY: [(&str, &str); 1] = [("choconveyorplanetb*", "color_v*")];
pub const LAVA: [(&str, &str); 1] = [("submarinevolcanoinside", "LavaUnderGorund_v")];
pub const LAVA_GLOWS: [&str; 2] = ["submarinevolcanoinside/lavaundergorund_v", "submarinevolcanobigcolumn/bigcalamop_mat_v"];
pub const ACCENT_LAMPS: &str = "reversegravityroomplanet/";
pub const ACCENT_LAMP_MOST: f32 = 20.0;

/// A far twin's ground that would follow its near model's largest class (hit_record::twin_of: Buoy Base's walls, now
/// Tier B) and is no metal: matte as the near model's own.
pub const TWIN_GROUND: [(&str, &str); 4] = [
    ("floaterlandplanetlow", "grass_lod_v"),
    ("floaterlandplanetlow", "mato_lod_v"),
    ("floaterlandplanetlow", "orange_lod_v"),
    ("floaterlandplanetlow", "owan_outside_v"),
];

/// The stages whose sky shows a sun or moon the game places (the traced sun the game's: rt-sw m5 logs, "the game's
/// sun"; Space Junk's and Boo's Boneyard's by the owner, 12-09): their sun never the key light or none, so the shadows
/// fall away from the sun the player sees.
pub const VISIBLE_SUN_STAGES: [&str; 10] = [
    "AstroGalaxy",
    "BreakDownPlanetGalaxy",
    "HeavenlyBeachGalaxy",
    "HeavensDoorGalaxy",
    "OceanFloaterLandGalaxy",
    "OceanPhantomCaveGalaxy",
    "PhantomGalaxy",
    "SandClockGalaxy",
    "StarDustGalaxy",
    "TriLegLv1Galaxy",
];
/// Highest a fixed sun stands over a stage whose sun the game sets low on its horizon (Sea Slide's), in degrees.
pub const LOW_SUN_STAGES: [(&str, f32); 1] = [("OceanFloaterLandGalaxy", 25.0)];
/// The most air a desert's golden haze may hold (Dusty Dune's: more washed its far planets to grey olive).
pub const HAZE_MOST: [(&str, f32); 1] = [("SandClockGalaxy", 0.00004)];

/// The skies of space (no air: rt_stages.tsv's air must be 0 under them) and the dark skies (a sky gain over 1.5 would
/// light a night scene as day).
pub const SPACE_SKIES: [&str; 9] =
    ["VROrbit", "VRDarkSpace", "GalaxySky", "MilkyWaySky", "RockPlanetOrbitSky", "KoopaVS1Sky", "KoopaVS2Sky", "FamicomMarioSky", "ChildRoomSky"];
pub const DARK_SKIES: [&str; 6] = ["PhantomSky", "AuroraSky", "VRDarkSpace", "KoopaVS1Sky", "KoopaVS2Sky", "VRSandwichSun"];

#[cfg(test)]
#[path = "rt_census_tests.rs"]
mod tests;
