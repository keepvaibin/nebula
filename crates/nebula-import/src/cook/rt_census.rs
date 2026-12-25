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
pub const NOT_FIRE: [(&str, &str, &str); 15] = [
    ("asteroidblockplanet", "Lava_v", "Toy Time's plain red signs, painted with a lava's picture"),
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

/// Two gems, by what each is in the world (the owner's m16 order 12-11, zero patchwork; with Agent 10's volumetric gem
/// law). Both: a skin of crisp glass mirror, ior 1.78 (within GEM_IOR_RANGE), roughness 0.015; a body that scatters
/// inside the solid in the gem's own hue (its colour or cast), never on its skin; a look in bent by it and out by its
/// far face; as thick as itself (gem_thickness); never drawn by the game over the traced picture (no raster row).
///
/// A cut crystal or jewel (CRYSTAL): clear with a small tint (owner 12-17, 12-22), 0.10 of its hue in what passes,
/// taken once over the way whatever its size (rt_transmit.hlsl), and a body CRYSTAL_BODY: white comes through with
/// 0.86 0.91 0.92 of its light, so what it holds is seen in its own colours. The cages, boxes and planet crystals
/// have one cool blue-white colour (their rows'): at the game's teal they read green (owner 12-22). The coin cages
/// and Star Bit boxes, the planets' crystal clusters, the Crystal Switch, the Comet Observatory's jewels and crystal
/// backs, the miniature's crystals, Kamek's wand jewel. At 0.6 and at 0.22 of their hue, taken again at every turn
/// inside, Gusty Garden's and Freezeflame's read as green bottle glass.
pub const CRYSTAL: Recipe = Recipe { class: "glass", roughness: Some(0.015), ior: Some(1.78), tint_keep: Some(0.10), body: Some(CRYSTAL_BODY) };
pub const CRYSTAL_BODY: f32 = 0.04;
pub const CRYSTAL_BODY_RANGE: (f32, f32) = (0.02, 0.06);
/// Clear cut crystal (CLEAR_CRYSTAL): paler still, for the capsule cages, the Observatory's inner cage, the coin cages'
/// cracks and the collected star's clear shell (the Power Star's and Grand Star's Empty).
pub const CLEAR_CRYSTAL: Recipe = Recipe { tint_keep: Some(0.06), ..CRYSTAL };
/// The crystals the player is to see in more of their colour than the rest: the tracer shows 0.7 of every crystal's tint
/// (rt_common.hlsli rt_gem_tinted), a sixth less than whole of the green boxes', the whole of the stones of Space Junk's first planet.
pub const BOX_CRYSTAL: Recipe = Recipe { tint_keep: Some(0.12), ..CRYSTAL };
pub const BOX_CRYSTALS: [(&str, &str); 1] = [("crystalbox*", "IndTex*")];
pub const WHOLE_CRYSTAL: Recipe = Recipe { tint_keep: Some(0.145), ..CRYSTAL };
pub const WHOLE_CRYSTALS: [(&str, &str); 1] = [("starduststartplanet", "CryA_v")];
/// The rolling rock's ruby: a deep stone of small body, polished round and dark in its own hue, its mesh's faces the planes inside it, where a Star Bit is lit through as one
/// even colour.
pub const DEEP_STONE: Recipe = Recipe { body: Some(0.05), ..STAR_BIT };
pub const DEEP_STONES: [(&str, &str); 1] = [("rock", "IndTex_v")];
/// The Star Bits are coloured gems, not clear crystal: a red one is red and a yellow one
/// yellow, their whole hue in what passes. A cluster's second skin (StarPieceClusterMat_v(2)) is none: it is
/// the star's own faces once more, for the painted sheen the game lays on them (CRYSTAL_SHELLS); traced, it hid the blue star.
pub const STAR_BIT: Recipe = Recipe { tint_keep: Some(1.0), body: Some(0.12), ..CRYSTAL };
pub const STAR_BITS: [(&str, &str); 3] = [("demopeachcastlegate", "StarPiece1_v*"), ("*star*", "StarPiece1_v*"), ("starpiececluster", "StarPieceClusterMat_v")];
pub const CLEAR_CRYSTALS: [(&str, &str); 6] = [
    ("crystalcage*", "CrackMat*"),
    ("capsulecage", "CrystalBackFace*"),
    ("powerstar", "Empty"),
    ("grandstar", "GrandStarEmpty"),
    ("bosskameck", "StarEmptyMat"),
    ("superspindriverempty", "lambert2_v*"),
];
pub const GEM_IOR_RANGE: (f32, f32) = (1.72, 1.78);
/// A gem is as thick as itself (Agent 10's m16 gem law, 12-11, board 10:16; zero patchwork). The rows give no
/// thickness: the cook sets it by the optics (a glass of a gem's index, GEM_IOR_RANGE) and the mesh, never by name
/// (gem_thickness). A closed gem (every edge shared by two faces) takes its measured 3V/A, so one traverse of its solid
/// (entry face to back-facing exit face, every TIR leg counted) is inside / thickness ~ 1: the shards 27 to 90 units,
/// the Power Star 36, the cages up to 509. An open crystal sheet (one wall and no far face: Space Junk's octagonal tube
/// and plates, the T-shape planet's crystal, the Observatory entrance tower's jewels) has no solid; half its bounds
/// read 135 to 383, a solid it is not. It takes OPEN_GEM_THICKNESS, 0, under the tracer's thin-glass line (kThinGlass
/// 4), and rt_transmit walks it as a sheet: each wall crossed one traverse, inside = wall / max(|cos|, 0.25), whose
/// wall cancels (scatter 1 - e^(-1/|cos|)): thin and clear straight on, three or four times along a grazing bevel,
/// never collapsed to nothing. A closed gem thinner than that line (crystalbox's walls, 2.7) is a sheet too.
pub const OPEN_GEM_THICKNESS: f32 = 0.0;

/// A gem's thickness: its measured 3V/A where its mesh is closed, else an open sheet's (OPEN_GEM_THICKNESS).
pub fn gem_thickness(measured: f32, closed: bool) -> f32 {
    if closed && measured > 0.0 { measured } else { OPEN_GEM_THICKNESS }
}

/// A gem by its optics: glass of a gem's index (the census holds every such glass to the gem family).
pub fn is_gem(glass: bool, ior: f32) -> bool {
    glass && ior >= GEM_IOR_RANGE.0
}
/// The coin cages' and the Star Bit boxes' bodies, clear cut crystal (CLEAR_CRYSTALS; their lamps: CRYSTAL_LAMP_MODELS).
pub const CAGE_BODIES: [(&str, &str); 3] = [("crystalcage*", "IndTex*"), ("crystalcage*", "CrackMat*"), ("crystalbox*", "IndTex*")];
pub const CRYSTAL_BODIES: [(&str, &str); 27] = [
    ("rock", "IndTex_v"),
    ("demopeachcastlegate", "StarPiece1_v*"),
    ("*star*", "StarPiece1_v*"),
    ("starpiececluster", "StarPieceClusterMat_v"),
    ("stardustrollingstepa", "lambert12_v"),
    ("crystalcage*", "IndTex*"),
    ("crystalcage*", "CrackMat*"),
    ("crystalbox*", "IndTex*"),
    ("starduststartplanet", "CryA_v"),
    ("assemblyblockplanet", "CryA_v"),
    ("assemblyblockparts?", "crystal_v"),
    ("tshapeplanet", "crystal_v"),
    ("crystalswitch", "lambert2"),
    ("crystalswitch", "lambert3"),
    ("astrobasecenter*", "jewelry*"),
    ("astrodomeentrance*", "jewelry*"),
    ("ministardustgalaxy", "*crystal_v"),
    ("powerstar", "Empty"),
    ("grandstar", "GrandStarEmpty"),
    ("capsulecage", "CrystalBackFace*"),
    ("heavensdoorinsideplanetpartsa", "CrystalBackFace*"),
    ("heavensdoormiddlerotatepartsb", "CrystalBackFace*"),
    ("bosskameck", "StickJewelIndTex_v"),
    ("spinningbox", "lambert15"),
    ("bosskameck", "StarEmptyMat"),
    ("superspindriverempty", "lambert2_v*"),
    ("starwand", "WandHead_v"),
];
/// The crystal family's painted layers, left out while tracing (traced hidden, never raster): its sheen shells
/// (CrystalFaceMat*: the traced Fresnel mirror instead), its dust, and Space Junk's screen warp.
pub const CRYSTAL_SHELLS: [(&str, &str); 11] = [
    ("starpiececluster", "StarPieceClusterMat_v(2)"),
    ("crystalcage*", "DustMat*"),
    ("capsulecage", "CrystalFaceMat*"),
    ("heavensdoorinsidecage", "CrystalFaceMat*"),
    ("heavensdoorinsideplanetpartsa", "CrystalFaceMat*"),
    ("heavensdoormiddlerotatepartsb", "CrystalFaceMat*"),
    ("astrodecoratepartsa", "CrystalFaceMat*"),
    ("astrodecoratepartsgeara", "CrystalFaceMat*"),
    ("bosskameck", "StickJewelHiLightMat_v"),
    ("starduststartplanet", "CryB_v"),
    ("assemblyblockplanet", "CryB_v"),
];
/// The coin cages' and Star Bit boxes' painted sheen: the cyan the game adds over the crystal, left out while tracing
/// (traced hidden, AAA 12-10: no row is left to the game's raster). The solid crystal's own traced Fresnel mirror and
/// refraction stand in for it (traced, pak-m6, its inner face met the walk into the crystal first and hid the coin). No
/// sheen is a light (rt_glow.tsv: every crystal cage and box 0).
pub const CRYSTAL_SHEENS: [(&str, &str); 2] = [("crystalcage*", "HiLightMat*"), ("crystalbox*", "HiLightMat*")];

/// Ice is one body (rt_ice.hlsli), and the game says which way a surface shows it.
///
/// ICE_BODIES: what it draws solid. materials.tsv names it (`thick=ice` or `ice-white`), so its class, its index, its skin and
/// its colour come from there and no row here says another; it is drawn, never hidden. Taken for clear glass (12-10 to
/// 12-22) these showed the empty space behind them: Freezeflame's slide a navy slab, its islands' ice a grey.
pub const ICE_BODIES: [(&str, &str); 17] = [
    ("assemblyblockpartsice?", "IceBackFaceMat_v"),
    ("iceball", "UraMat_v"),
    ("icecube", "lambert2"),
    ("icesliproad", "IceFlame_v"),
    ("icecannonplanet", "IceFlame_v"),
    ("icemountainplanet", "Ice01_v"),
    ("icemountainplanet", "marb01L_v"),
    ("icemountainplanet", "marb02L_v"),
    ("icemountainseesawslip?", "Amarb01L_v"),
    ("icemountainseesawnoslipa", "Amarb01L_v"),
    ("iceringfireplanet", "MeltIce_v"),
    ("icelavaislandicemovablestepa", "Hyouga_v"),
    ("twinfalllakeplanet", "kori_v"),
    ("twinfalllakeplanetlow", "kori_v"),
    ("mirrormodeltwinfalllake", "kori_v"),
    ("miniicevolcanogalaxy", "Ice1_v"),
    ("driftwood", "wood011_v"),
];
/// The far walls of the slabs of ICE_SKINS: solid to the game alone, which bends and tints a copy of the frame on them. Hidden while
/// tracing: the look through the clear skin is bent by its facets and goes on to what really stands behind. Drawn, they were a
/// painted blue between the eye and the sky under Freezeflame's lake (the owner, 12-22).
pub const ICE_FAR_WALLS: [(&str, &str); 7] = [
    ("iceringiceplanet", "BackFaceMat"),
    ("icesliproad", "BackFaceMat"),
    ("icecannonplanet", "BackFaceMat"),
    ("iceringfireplanet", "Ice_01_v"),
    ("icemountainplanet", "AIceBack01_v"),
    ("icemountainseesawslip?", "BIceBack01_v"),
    ("icelavaislandicemovablestepa", "Ice01_v"),
];
/// The clear face of a slab, whose far wall is one of ICE_FAR_WALLS or ICE_BODIES (the game winds that wall to face in, and adds
/// this face over it as painted light): ice looked through, with the cracks and the frozen flames in it where they stand. The plates of
/// ice Ice Mario makes too: closed, clear, their own picture (blue, white at the edges) the light in them. `body`:
/// under a being's (rt_ice.hlsli kIcePainted), so it is the slab's and has no paint of its own.
pub const ICE_SKIN: Recipe = Recipe { class: "glass", roughness: Some(0.03), ior: Some(1.31), tint_keep: None, body: Some(0.3) };
pub const ICE_SKINS: [(&str, &str); 12] = [
    ("icestep", "IceStep01_Mat"),
    ("icestepnoslip", "IceStepNoSlip_Mat"),
    ("iceringiceplanet", "FaceMat"),
    ("icesliproad", "FaceMat"),
    ("icecannonplanet", "FaceMat"),
    ("assemblyblockpartsice?", "IceFaceMat_v"),
    ("iceringfireplanet", "Ice_03_v"),
    ("icemountainplanet", "CIceFace01_v"),
    ("icemountainseesawslip?", "DIceFace01_v"),
    ("icelavaislandicemovablestepa", "Ice03_v"),
    ("iceball", "OmoteMat_v"),
    ("icecube", "lambert2(2)"),
];
/// The skins and the far walls whose light the game bends by its picture of crystal facets: materials.tsv gives each that picture
/// (thick=ice:BEND:EVEN:IceCrystal), for the lean of its facets and the light in them (rt_ice.hlsli ice_light_of): BEND, how far
/// a facet's level moves the read, in fours of the picture; EVEN, the light its far wall adds everywhere. Bare, Freezeflame's
/// lake was one flat navy under a sheet of window glass (to 12-22).
pub const ICE_FACETS: &str = "IceCrystal";
pub const ICE_FACETED: [(&str, &str); 14] = [
    ("iceringiceplanet", "FaceMat"),
    ("iceringiceplanet", "BackFaceMat"),
    ("icesliproad", "FaceMat"),
    ("icesliproad", "BackFaceMat"),
    ("icecannonplanet", "FaceMat"),
    ("icecannonplanet", "BackFaceMat"),
    ("iceringfireplanet", "Ice_03_v"),
    ("iceringfireplanet", "Ice_01_v"),
    ("icemountainplanet", "CIceFace01_v"),
    ("icemountainplanet", "AIceBack01_v"),
    ("icemountainseesawslip?", "DIceFace01_v"),
    ("icemountainseesawslip?", "BIceBack01_v"),
    ("icelavaislandicemovablestepa", "Ice03_v"),
    ("icelavaislandicemovablestepa", "Ice01_v"),
];
/// Blocks the game blends whole: ice looked through with no far wall of its own, as thick as its solid; its painted sheen layer
/// is left out while tracing (ICE_BLOCK_SHEENS).
pub const ICE: Recipe = Recipe { class: "glass", roughness: Some(0.025), ior: Some(1.31), tint_keep: Some(0.25), body: Some(0.22) };
pub const ICE_BLOCKS: [(&str, &str); 1] = [("icebox", "IceBox01_Mat_v")];
pub const ICE_BLOCK_SHEENS: [(&str, &str); 1] = [("icebox", "IceBox00_Mat_v_x")];
/// Stone that the game draws with a painted icy sheen, never clear ice, crystal or glass: Freezeflame's stone tower
/// (icemountainplanet Hyouga03_v, its map Rock_006_C, opaque). As clear ice (ICE_SHEETS) the clear pass laid its program
/// (signed registers, C0.a -17 and C1.a -153) as the body: solid magenta 129 64 106 (RTAAA-019). A polished stone gloss
/// in its own grey (a colour cell, no program: its stages read only the painted reflection's map, which the tracer reads
/// black; traced from its program it was a black base under a magenta reflection, Agent 3 12-10 12:56), a stone's
/// colour: saturation at most STONE_SATURATION_MOST, never in MAGENTA_HUE.
pub const STONE: Recipe = Recipe { class: "gloss", roughness: Some(0.35), ior: None, tint_keep: None, body: None };
pub const STONE_SATURATION_MOST: f32 = 0.35;
/// The hues (degrees) of magenta: a colour a row gives in them at a saturation over MAGENTA_SATURATION is magenta.
pub const MAGENTA_HUE: (f32, f32) = (285.0, 345.0);
pub const MAGENTA_SATURATION: f32 = 0.25;
/// The Observatory's mirror floors: glass, metal MIRROR_FLOOR_METAL (rt_clear.hlsl reads a glass row's metal as a back
/// silvering: Mario, Rosalina and the core mirrored, no painted-sheen glare), roughness 0.02, ior 1.5. 0.3 (the owner
/// 12-18): at 0.7 the starry sky overhead drowned the star inlays under the glass.
pub const MIRROR_FLOORS: [(&str, &str); 2] = [("astrobasea", "glass_v_x"), ("astrobaseb", "glass_v_x")];
pub const MIRROR_FLOOR_METAL: f32 = 0.3;
/// The Beacon's turning ring (the owner 12-18 and 12-22): named Ice and drawn blended (the clear layer's), but a solid
/// ring, crisp and mirrored about the core: a smooth pane of green glass, faintly silvered (BEACON_RING_METAL), its own
/// green or gold held (BEACON_RING_TINT_KEEP) in a body (BEACON_RING_BODY) lit by the sun and the sky. Silvered 0.85 with
/// no body it mirrored the dark about it and read black; as clear ice (ICE) it read cloudy and see-through. Roughness
/// 0.02, ior 1.5.
pub const BEACON_RINGS: [(&str, &str); 1] = [("astrorotatestep?", "Ice_v")];
pub const BEACON_RING_METAL: f32 = 0.1;
pub const BEACON_RING_TINT_KEEP: f32 = 0.8;
pub const BEACON_RING_BODY: f32 = 0.8;
pub const STONE_NOT_CLEAR: [(&str, &str); 1] = [("icemountainplanet", "Hyouga03_v")];
/// The words of a stone or rock material's name (lower case) that no clear family may hold (ICE, CRYSTAL, SPHERE,
/// GLAZED, the bubbles): a clear thing named so is a stone that took a clear recipe.
pub const STONE_WORDS: [&str; 5] = ["rock", "stone", "brick", "iwa_", "renga"];
/// The sheets of cracks the game draws in its ice, between the skin and the far wall: light added where they stand, seen through
/// the skin, never a glass body of their own.
pub const ICE_CRACKS: [(&str, &str); 6] = [
    ("iceringiceplanet", "CrackMat_v"),
    ("icesliproad", "CrackMat_v"),
    ("icecannonplanet", "CrackMat_v"),
    ("icemountainplanet", "BIceCrack01_v"),
    ("icemountainseesawslip?", "CIceCrack01_v"),
    ("iceringfireplanet", "Ice_02_v"),
];

/// Clear hollow glass shell (the owner's m15 order 12-11, zero patchwork): every hollow glass of the game, a thin
/// double-faced wall (thickness HOLLOW_GLASS_THICKNESS), ior 1.5, roughness 0.015, no body at all: crisp reflective
/// glass, never an opaque or frosted fill. The spheres and domes below (SPHERE), the Starshrooms' and the Phantom ship's
/// windows and the warp pod's lens (GLAZED), Space Junk's dome over its maze (GLASS_DOMES). The m13-m14 frosted bodies
/// over the void (0.30 on Space Junk's dome and balls) are gone.
pub const HOLLOW_GLASS: Recipe = Recipe { class: "glass", roughness: Some(0.015), ior: Some(1.5), tint_keep: None, body: Some(0.0) };
pub const HOLLOW_GLASS_THICKNESS: f32 = 0.0;
/// Glass spheres and domes (Rolling Gizmo's Star Ball the reference; the owner over RTQA-013): HOLLOW_GLASS, a light
/// 0.15 tint: sharp reflections of the sky and starfield, what is inside seen
/// through. Space Junk's pull-star bubbles and the UFO's dome, Good Egg's capsule, the Observatory's machine dome. Their
/// painted inside and rim glow are left out (SPHERE_SHELLS): no opaque or cloudy shell. A sphere whose inside is left
/// out is a shell (thickness 0, its two walls): its far face was that inside, so as a solid a look into it met no face
/// to leave by and ended on nothing, the disc and the fish inside the Snow Capsule's ball gone (RTAAA-007, Agent 3
/// 12-10 04:25, p26).
/// Each sphere's tint its own (SPHERE_TINTS, AAA 12-10): Space Junk's balls a sapphire-cyan edge 0.30 (the owner, m12
/// audit 12-10: at 0.18 they read as nothing against dark space), Good Egg's capsule crystal clear 0.10, the rest 0.15.
pub const SPHERE: Recipe = HOLLOW_GLASS;
pub const SPHERE_TINTS: [(&str, &str, f32); 5] = [
    ("bluestarcupsuleplanet", "FaceMat_v", 0.30),
    ("ufobluestarcupsule", "FaceMat", 0.30),
    ("reversegravitytowerplanet", "IceMat_v", 0.10),
    ("reversegravitytowerplanetlow", "IceMat_v", 0.10),
    ("astrodomeentrancemachine", "mekadome1_v", 0.15),
];
pub const SPHERES: [(&str, &str); 5] = [
    ("bluestarcupsuleplanet", "FaceMat_v"),
    ("ufobluestarcupsule", "FaceMat"),
    ("reversegravitytowerplanet", "IceMat_v"),
    ("reversegravitytowerplanetlow", "IceMat_v"),
    ("astrodomeentrancemachine", "mekadome1_v"),
];
/// The water-filled globes (Snow Cap's, Space Junk's water planets: lavatransparentplanet, near and far): a ball of
/// water, WATER_GLOBE (a body of 0.30: before black space clear water with none shows nothing), crisp highlights and a clear view of the island inside, in the
/// cyan-blue of that water (WATER_GLOBE_HUE, WATER_GLOBE_SAT). The game paints the water with its inner shell (BackMat,
/// a tinted copy of the frame), which the tracer leaves out. With no row the globe cooked clear white and showed no
/// water (RTAAA-024); as a 1.5 pane its tint was a faint cast; as a solid at water's index with no law, its 1.333 lens
/// doubled the dark core over the lower globe.
/// Water's index (WATER_GLOBE_IOR, within 0.015) and a solid's thickness (WATER_GLOBE_THICKNESS) are the key to the
/// water-globe law (Agent 10, rt_transmit, 12-11): the globe is walked straight through, as the game draws it, with no
/// lens; over its chord it keeps colour ^ (way inside / thickness), and the seas' water light (kWaterBody) fills what
/// that takes. So the row's colour per WATER_GLOBE_THICKNESS is the water's strength, the same law as every sea.
pub const WATER_GLOBES: [(&str, &str); 2] = [("lavatransparentplanet", "FaceMat"), ("lavatransparentplanetlow", "FaceMat")];
pub const WATER_GLOBE_IOR: f32 = 1.333;
pub const WATER_GLOBE_THICKNESS: f32 = 1000.0;
pub const WATER_GLOBE: Recipe = Recipe { class: "glass", roughness: Some(0.015), ior: Some(WATER_GLOBE_IOR), tint_keep: Some(0.30), body: Some(0.30) };
/// The globe's inner shell, the game's water (a tinted copy of the frame): left out while tracing, its colour the row's.
pub const WATER_GLOBE_SHELLS: [(&str, &str); 1] = [("lavatransparentplanet", "BackMat")];
pub const WATER_GLOBE_HUE: (f32, f32) = (190.0, 205.0);
/// Balls of water fired through the air (m17 audit: the water cannon's bullets, translucent 0.45 before): the water
/// globe recipe, as thick as their own solid (no thickness cell), their painted rim left out (WATER_BALL_HALOS).
pub const WATER_BALLS: [(&str, &str); 1] = [("waterbullet", "WaterBullet01_Mat")];
pub const WATER_BALL_HALOS: [(&str, &str); 1] = [("waterbullet", "WaterBullet00_Mat_v_x")];
/// Water the game draws opaque (blend 0: no copy of the frame, nothing seen through it): smooth water over its own
/// colour (WATER_COAT: gloss, roughness 0.05, metal 0), never a painted sprite highlight (0.58 to 0.65 before).
pub const WATER_COAT: Recipe = Recipe { class: "gloss", roughness: Some(0.05), ior: None, tint_keep: None, body: None };
pub const WATER_COATS: [(&str, &str); 6] = [
    ("waterbazooka", "WaterBazooka1_v"),
    ("waterbazooka", "WaterBazooka2_v"),
    ("waterbazookabreak", "WaterBazooka1_v*"),
    ("waterbazookabreak", "WaterBazooka2_v*"),
    ("waterpressure", "WaterPressure1_v"),
    ("waterpressure", "WaterPressure2_v"),
];
pub const WATER_GLOBE_SAT: (f32, f32) = (0.6, 0.9);
/// A sphere whose program's colour is a register the game sets live (the cooked one white): its row gives the light cyan
/// cast the owner asks of clear glass (a cast, never the game's full cyan; RTAAA-002's crystals the same), as a colour
/// whose hue is in SPHERE_CAST_HUE and saturation in SPHERE_CAST_SAT. The Snow Capsule's ball laid its cooked white
/// as a veil over the disc and the clouds inside, where the game lays its cyan (RTAAA-007, Agent 3 and Agent 9 12-10 06:06).
pub const SPHERE_CASTS: [(&str, &str); 2] = [("ufobluestarcupsule", "FaceMat"), ("bluestarcupsuleplanet", "FaceMat_v")];
/// Crystals holding Star Bits or coins, seen against warm decks and huts: the same light cyan cast (RTAAA-002 on m7:
/// Koopa Jr.'s ship and Hell Prominence read yellow-white through clear crystal; RTQA-044 on m10: Freezeflame's cages,
/// whose program reads grey or white, took the hut's wood as rose-pink rims). The crystal body's hue is the record's
/// colour alone (Agent 10, AAA 12-10), so each crystal whose program carries no hue holds a cast here.
/// The cages' second IndTex (crystalcagem, crystalcages) is their cracks, a picture of its own: no cast.
pub const CRYSTAL_CASTS: [(&str, &str); 11] = [
    // The box an item stands in: green in the game before any background, though its MAT0 alone is a pale blue (the
    // green is its added sheen and what is set live), and a faint grey-blue diamond traced by its MAT0.
    ("crystalbox", "IndTex*"),
    ("crystalboxbreak", "IndTex*"),
    ("stardustrollingstepa", "lambert12_v"),
    ("crystalcagel", "IndTex*"),
    ("crystalcagelbreak", "IndTex*"),
    ("crystalcagem", "IndTex"),
    ("crystalcages", "IndTex"),
    ("crystalcagesbreak", "IndTex*"),
    ("crystalcagestick", "IndTex*"),
    ("starduststartplanet", "CryA_v"),
    ("tshapeplanet", "crystal_v"),
];
/// A crystal's cast (CRYSTAL_CASTS): one cool blue-white for the cages, the boxes and the planets' crystals (owner
/// 12-22: clear with a slight tint; at the game's own teal, saturation 0.45 and over, they read teal). The row keeps
/// 0.10 of it, so what passes is nearly white.
pub const CRYSTAL_CAST_HUE: (f32, f32) = (180.0, 200.0);
pub const CRYSTAL_CAST_SAT: (f32, f32) = (0.3, 0.5);
/// Space Junk's blue (0.45 0.80 1.0, AAA 12-10) at hue 202 and saturation 0.55.
pub const SPHERE_CAST_HUE: (f32, f32) = (185.0, 205.0);
pub const SPHERE_CAST_SAT: (f32, f32) = (0.3, 0.7);
/// Glass balls seen against black space (m17 audit): clear glass with nothing behind them but the dark, they vanished but
/// for their reflections; a faint milky body (VOID_SPHERE_BODY, within VOID_SPHERE_BODY_RANGE) shows the ball, its
/// inside still seen clearly.
pub const VOID_SPHERES: [(&str, &str); 2] = [("bluestarcupsuleplanet", "FaceMat_v"), ("ufobluestarcupsule", "FaceMat")];
pub const VOID_SPHERE_BODY: f32 = 0.08;
pub const VOID_SPHERE_BODY_RANGE: (f32, f32) = (0.06, 0.10);
/// Tinted clear glass (m17 audit): hollow glass (HOLLOW_GLASS) that keeps more of its own colour than a window, each
/// its share: the Bowser stages' green glass, the Observatory's pink floor, the light
/// dome, the Life Mushroom's case, the bubble planet's and the marble's glass.
pub const TINTED_PANES: [(&str, &str, f32); 8] = [
    ("astrobasec", "PinkClearfloor_v", 0.30),
    ("koopabattlemapplanet", "GlassMat", 0.30),
    ("koopabattlemapplanetvs3lv3", "GlassMat", 0.30),
    ("koopaplatedamage", "GlassMat_v_x", 0.30),
    ("lightdome", "LightDomeMat_v_x", 0.15),
    ("poweruplife", "Glass", 0.15),
    ("trialbubblesplanet", "lambert4_v", 0.15),
    ("marbleplanet", "BackInsideMat", 0.15),
];
/// A glass globe as big as a planet (Deep Dark's, 3362 units across). The white rim that shows a glass ball in the hand is as wide on it as
/// the screen's half and stood several skins deep: an opaque white band. Its two skins have PLANET_GLOBE_SHINE of a ball's shine, and the shader
/// takes the rim by its square (rt_clear.hlsl), so the globe is clear to its edge. Every other glass keeps its class's own shine, and its rim.
pub const PLANET_GLOBES: [(&str, &str); 2] = [("marbleplanet", "ABackFaceMat"), ("marbleplanet", "BackInsideMat")];
pub const PLANET_GLOBE_SHINE: f32 = 0.25;
/// Insect wings: a soft translucent membrane, the game's own blended draw (its painted veins at the art's alpha), 0.4
/// rough, INSECT_WING_THROUGH of the sun through it; no index, no thickness, no tint: never the clear layer's glass,
/// whose refraction and crisp Fresnel rim drew them as bubbles (w5 P0, owner item 9).
pub const INSECT_WING: Recipe = Recipe { class: "translucent", roughness: Some(0.4), ior: None, tint_keep: None, body: None };
pub const INSECT_WING_THROUGH: f32 = 0.5;
pub const INSECT_WINGS: [(&str, &str); 4] =
    [("beemariowing", "WingMat"), ("honeyqueenwing", "lambert2_v_x*"), ("bossstinkbugwing", "Wing_v*"), ("bossstinkbugwing", "lambert2_v_x*")];
/// The census families every pair of which a row reviews (m17: zero unreviewed glass or water): the review's
/// (rt_materials.tsv) or, for water, the water table's (rt_water.tsv).
pub const REVIEWED_FAMILIES: [&str; 2] = ["crystal, glass or shell", "water"];
pub const SPHERE_SHELLS: [(&str, &str); 3] =
    [("bluestarcupsuleplanet", "BackMat_v"), ("bluestarcupsuleplanet", "HaloMat_v_x"), ("ufobluestarcupsule", "BackMat")];

/// Tier A, bare metal: metal 1 at its physical finish (tier_a_finish: a real traced mirror, never a chalky one). Every
/// row of class metal is Tier A; these the owner named, each with its metal kind: Space Junk's start platform and assembly planet,
/// Loopdeeswoop's two gold spheres on its gate; and RTQA-023's metal trim, polished silver: the flip panels' rims (as a
/// coat over their khaki art they read flat khaki) and Ghostly's Starshroom door ring (in its art's grey 0.34 of it).
/// Tier A's two finishes (the owner's m15 order 12-11): polished or machined bare metal at TIER_A_POLISHED, weathered
/// or bolted hull iron at TIER_A_WEATHERED, each within the owner's range. The e39/e43/RTQA-023 blur of 0.25 to 0.28 is
/// gone: under a uniform sky it turned flat metal into flat grey (Megaleg's pedestal cap, holeplanet iron02_v/iron03_v).
pub const TIER_A_POLISHED: f32 = 0.14;
pub const TIER_A_WEATHERED: f32 = 0.22;
pub const TIER_A_POLISHED_RANGE: (f32, f32) = (0.12, 0.16);
/// Bare metals the owner gave a finish of their own (model, material, roughness): Battlerock's disks an industrial iron
/// deck (12-17: darker metallic grey, its roughness and highlights), which polished mirrored its bright sky as cream.
pub const OWNER_FINISHES: [(&str, &str, f32); 7] = [
    ("hugebattleshipplanet", "partsY_v", 0.30),
    // The sand planet's horns (row 639): a dull grey steel; polished they mirrored the sky and stood blue.
    ("flexiblesandplanet", "TogeMat_v", 0.45),
    // Battlerock's saucers: mirror-polished chrome (the owner's Wii reference, 12-18: the starfield, the nebula's streaks
    // and Mario sharp in them; at 0.40 the nebula smeared into cream over their tops).
    ("ufonormalb", "MetalMat", 0.08),
    ("ufonormalb", "MetalMat(2)", 0.08),
    ("ufonormalb", "MetalMat(3)", 0.08),
    ("ufonormald", "MetalMat", 0.08),
    ("ufostronga", "MetalMat", 0.08),
];
pub const TIER_A_WEATHERED_RANGE: (f32, f32) = (0.20, 0.24);
/// The finish the owner gave a bare metal itself (OWNER_FINISHES), which stands over tier_a_finish.
pub fn owner_finish(model: &str, material: &str) -> Option<f32> {
    OWNER_FINISHES.iter().find(|(m, n, _)| *m == model && *n == material).map(|f| f.2)
}
/// A metal the game paints as a mirror (a painted reflection of this share or more of its look, census column 10) is
/// polished whatever its name.
pub const TIER_A_MIRROR_SHARE: f32 = 0.30;
/// Tier A metals whose program saturates to white where the game draws it (lerp(C0, C1, map) + ras, the ras its lit
/// vertex colour near 1): Space Junk's rim, C0 orange-red. Read without the ras, the map's dark lines showed C0 as red
/// stripes (L-SJP). Its row sets the white (each channel at least PROGRAM_SATURATED_LEAST, within
/// PROGRAM_SATURATED_SPREAD of each other), which leaves the program out.
pub const PROGRAM_SATURATED: [(&str, &str); 1] = [("starduststartplanet", "MetalC_v")];
/// Faces the game draws in their own colour with an env sheen added over them (the added mark): a gloss, never a metal
/// in the sheen's tint, which the tracer draws as a black mirror with the highlight alone (Flip-Swap's red spiked
/// blocks, RTAAA-008 item 76).
pub const ADDED_SHEEN_FACES: [(&str, &str); 1] = [("sidespikemovestepa", "lambert3_v")];
/// Glows the game draws that light nothing: the comet's painted streak over the Observatory's dome. Every other glow is
/// a light at its physical value (AAA 12-10, the owner: never RT-off's unlit): Captain Toad's headlamp (CAPTAIN_TOAD_LAMP),
/// the coins and Star Bits a collectible's glint (GLINTS).
pub const UNLIT_GLOWS: [&str; 1] = ["astrodomecomet"];
/// Captain Toad's headlamp: its lamp's material a warm gold light of this many candela (1000 washed Toy Time's red
/// block to salmon, RTQA-041), a spot of CAPTAIN_TOAD_SPOT (inner, outer half-angles in degrees: its mesh a flat disc,
/// so only its row can make it one, Agent 3 12-10 18:46).
pub const CAPTAIN_TOAD_LAMP: (&str, f32, f32) = ("kinopiogoodslight/lambert27_v_x", 400.0, 500.0);
pub const CAPTAIN_TOAD_SPOT: (f32, f32) = (20.0, 38.0);
/// The collectibles whose glow is a gentle close-range glint (GLINT candela): no pool on the ground under them (the
/// orange pool under Captain Toad was the coin pick-up's sparkle effect, rt_effects.tsv CoinGet01, now 0).
pub const GLINTS: [&str; 8] =
    ["coin", "coinflower", "koopaplatecoin", "starpiece", "starpiececluster", "starpiecemother", "kinopiogoodsstarpiece", "ticofatgoodsstarpiece"];
pub const GLINT: (f32, f32) = (45.0, 60.0);
/// The electric rails' light on what they run beside, candela a metre: a faint even glow in the rail's own colour, as strong as the
/// RingBeamer's ring (the owner, 12-22; at 200 it lit a sunless stage's ground several times past its exposure). The fence is the
/// light: its posts (electricrailpoint) are golden balls with no row.
pub const RAILS: [&str; 2] = ["electricrail", "electricrailmoving"];
pub const RAIL: (f32, f32) = (4.0, RING_MOST);
/// The most the RingBeamer's ring gives, candela a metre: a thin line of light over a lit deck, where a rail runs in the
/// dark. At 10 its red on the floor was 3 %, not seen; at 80 too bright (the owner, 12-22). 30 is about 9 %: just seen.
pub const RING_MOST: f32 = 40.0;
/// The heroes' and hazards' lights (rt_glow.tsv key, least candela): the spec's values (AAA 12-10).
/// The player's forms are FORM_LIGHTS (their light split over their materials).
pub const HERO_LIGHTS: [(&str, f32); 15] = [
    ("powerstar", 1000.0),
    ("grandstar", 2500.0),
    ("tico", 650.0),
    ("ticobaby", 650.0),
    ("ticofat", 650.0),
    ("ticocomet", 650.0),
    ("skeletalfishbosslight/lightcone_eyea_v_x", 1800.0),
    ("submarinevolcanoinside/lavaundergorund_v", 1500.0),
    ("beamgoroundbeam/sparkmat", 800.0),
    ("jumpbeamerbeam/beam", 30.0),
    ("ringbeamer/ray_v", 800.0),
    ("bosskameckbarrier/kekkai_v_x", 600.0),
    ("dorayakifortressplanet/birikage_v_x", 600.0),
    ("piefortress/birikage_v_x", 600.0),
    ("koopashockwave", 1200.0),
];
/// The player's forms' lights (m17): the form's whole light in candela, split over its materials by their own rows
/// (rt_glow.tsv model/material), its model row 0. The renderer makes one lamp of each glowing draw (rt_glue.cpp: a lamp
/// a mesh), so a model row of 1500 made the rainbow form's seven drawn materials 10500 cd and the ice form's 2450.
pub const FORM_LIGHTS: [(&str, f32); 7] = [
    ("invinciblemario", 1500.0),
    ("invincibleluigi", 1500.0),
    ("icemario", 350.0),
    ("iceluigi", 350.0),
    ("icemariomat", 350.0),
    ("teresamario", 60.0),
    ("teresaluigi", 60.0),
];
/// The light cones (m17): rt_glow.tsv key, then the cone's half-angles (inner, outer) in degrees as measured from its
/// mesh the runtime's way (rt_emitters.h rt_cone_of: the box's longest side, each end's widest vertex within 0.15 of the
/// length; outer the atan of the widening, inner kRtSpotInnerShare of it). Each a spot with its row's light.
pub const CONE_LIGHTS: [(&str, f32, f32); 4] = [
    ("skeletalfishbosslight/lightcone_eyea_v_x", 2.3, 4.4),
    ("tripodbosseyelight/eyelightcone_v_x", 8.2, 15.5),
    ("bosscrab/lightcone_v_x", 2.5, 4.7),
    ("searchlightcone/searchlightcone1_v_x", 1.4, 2.7),
];
/// Bubbles, traced (Seam 2, 12-10): never the game's raster shell. In air a soap film (THIN_FILM): water's index, a shell
/// of thickness 0, no tint, no body: the clear pass's film colours (rt_clear.hlsl rt_film_swing: glass of water's index
/// thinner than kRtFilmThick). In water a body of air (AIR_BODY): index 1.0, under kRtAirMost, its rim the Fresnel mirror
/// whole past the critical angle (rt_clear.hlsl air_body), a shell (thickness 0) as the film.
pub const THIN_FILM: Recipe = Recipe { class: "glass", roughness: Some(0.012), ior: Some(1.333), tint_keep: Some(0.0), body: Some(0.0) };
pub const THIN_FILM_BUBBLES: [(&str, &str); 1] = [("itembubble", "LifeBubble_Mat")];
/// The air bubble a solid ball of air (AAA 12-10): thickness AIR_BODY_THICKNESS, so rt_transmit bends the view through
/// it as air in water does (a shell of thickness 0 bent nothing), its rim the mirror past the critical angle. Its index
/// AIR_INDEX: over 1.0, since the record packs a clear index as (ior - 1) x 100 and 0 means the class's own glass 1.5
/// (Agent 10 12-10 17:45: at 1.0 the bubble reached the shaders as glass), under kRtAirMost (1.05).
pub const AIR_BODY: Recipe = Recipe { class: "glass", roughness: Some(0.01), ior: Some(AIR_INDEX), tint_keep: Some(0.0), body: Some(0.0) };
pub const AIR_INDEX: f32 = 1.01;
/// kRtAirMost: a clear index under it is air to the shaders.
pub const AIR_MOST: f32 = 1.05;
pub const AIR_BODY_THICKNESS: f32 = 80.0;
pub const AIR_BUBBLES: [(&str, &str); 1] = [("airbubble", "LifeBubble_Mat")];
/// Glazed windows (RTAAA-005, Seam 2): clear glass, ior 1.5, roughness 0.03, a thin pane (thickness 0) whose art is a
/// frosted backing (body GLAZED's: its program's pale silvery-blue, lit softly, rt_clear.hlsl's glazed pane), the traced
/// mirror over it. The Starshroom's
/// dome and the ships' windows: as the game's raster they were a silent no-op on the opaque draws, as painted gloss a
/// dark mirror, as clear glass a dark cabin seen through (RTQA-007).
/// The spec's mode 4 (AAA 12-10): crystal-clear glass, roughness 0.015, tint 0.10, no body (the frosted body 0.7 of m8
/// veiled the Starshroom's porthole and hid the Toad in its cabin, RTQA-043). The warp pod's lens a window too.
pub const GLAZED: Recipe = Recipe { tint_keep: Some(0.10), ..HOLLOW_GLASS };
pub const GLAZED_WINDOWS: [(&str, &str); 17] = [
    ("ufokinoko", "lambert4_v"),
    ("ufokinokolanding", "lambert4_v"),
    ("teardropplanet", "lambert4_v"),
    ("phantomship?", "shipwindow_v"),
    ("warppod", "LensMat"),
    ("astrodomeentrancekitchen", "glass_v_x"),
    ("astrodomeentrancewell", "glass_v_x"),
    ("astrodomeentrancemachine", "glass_v"),
    ("astrodomewell", "zz_kasan_v_x"),
    ("sandstreamhightowerplanet", "glass00_v"),
    ("shockwavegenerator", "glass_omote_v"),
    ("teresamansionplanet?", "glass_v"),
    ("teresaroomplanet", "DummyMat_v"),
    ("teresaracegoalplanet", "lambert23_v"),
    ("electricbazookaplanet", "Glass_00_v"),
    ("waterbazookacapsule", "WBCapsule_Mat_v*"),
    ("bathtubplanet", "lambert3_v"),
];
/// Windows with nothing modelled behind them: the Starshrooms with no cabin (no CockpitMeter_v or UFO_InsideWall_v in
/// the model) and the wooden ship's window on teardropplanet (its cockpit is the Starshroom's, behind lambert4_v).
/// The game draws them opaque (blend 0, no copy of the frame), so the renderer puts them on the opaque layer, where a
/// glass row's frosted body (rt_clear.hlsl) never runs: as glass, body 0.8, they were dark mirrors over black (m12,
/// RTAAA-032). A crisp clear coat over the lit pale silver pane instead: BACKED_COAT (gloss, roughness 0.02, metal 0)
/// in BACKED_COLOUR, the sky mirrored sharply over a lit backing, in the real time and the path tracer alike. The
/// Starshrooms with a cabin stay clear glass (GLAZED_WINDOWS), their Toad seen inside.
pub const BACKED_WINDOWS: [(&str, &str); 10] =
    [("ufokinokolow", "lambert4_v"), ("ufokinokolandingastro", "lambert4_v"), ("teardropplanet", "shipwindow_v"),
    ("oceanringplanet", "window_v"),
    ("astrodomekitchen", "Window01_v"),
    ("astrodomebedroom", "DomeMat_v"),
    ("beamgoroundplanet", "beamglass_v"),
    ("beamgoroundplanet", "beamglass_v(2)"),
    ("koopabattlemapplanetvs2", "GlassMat"),
    ("electricbazookaplanetlow", "bottleLow_v"),
];
pub const BACKED_COAT: Recipe = Recipe { class: "gloss", roughness: Some(0.02), ior: None, tint_keep: None, body: None };
/// The pane's pale silvery blue (sRGB): the hue of the Starshroom window's program (0.50 0.66 0.70 as cooked), lifted to
/// a pale silver, the one colour of every backed window.
pub const BACKED_COLOUR: [f32; 3] = [0.75, 0.80, 0.84];
/// The Astro core's crystal shell (gold6 playtest): its dark ring with the red rim, as Enhanced draws it. The game draws it
/// opaque and unlit, its ring and rim its own painted look. As a gem it refracted the sky into a flat dark-blue wall, as a
/// thin clear pane it traced dark, and as a smooth coat its grazing mirror showed the lit stone walk as a grey band (its base
/// is black, so a darker colour cannot help). Painted instead, with no shine: it shows the game's own picture of it
/// (rt_surface.hlsl rt_shows_itself), as the core's CoreMat does; no roughness, metal, colour or shine of its own.
pub const CORE_SHELL_COATS: [(&str, &str); 2] = [("astrodecoratepartsa", "CrystalBackFace*"), ("astrodecoratepartsgeara", "CrystalBackFace*")];
/// Glass domes the game names ice (IceMat): Space Junk's dome over the small maze planet (RTQA-013, lk-sjg-capsule):
/// clear glass by GLAZED, a thin pane, never ICE's frost body (a milky veil over the planet inside, Agent 10 12-10 18:58).
/// The bell about Gateway's Grand Star is one too: as a cut stone every flat of its wall bent the star's room its own way, a dome of blocks.
pub const GLASS_DOMES: [(&str, &str); 3] =
    [("smallmazeplanet", "IceMat"), ("smallmazeplanetlow", "IceMat"), ("heavensdoorinsidecage", "CrystalBackFace*")];
/// Openings the game draws as a dark hole: matte (dielectric, roughness 1, metal 0), no reflection, their program kept:
/// the warp pipe's inner cap (L-MTL-pipe1: its inside traced a glossy green bowl where the game draws black).
pub const MATTE_OPENINGS: [(&str, &str); 1] = [("earthenpipe", "EarthenPipeMat_v_x")];
/// Materials whose colour the game sets live, kept as their program (kind program, never a cooked colour, so never of
/// class metal, which keeps none): the Observatory's star plates, a polished silver (a gloss of metal 1: the F0 the
/// program's colour, dark with no Grand Star returned; as class metal a cooked white silver, 4.6x RT off at 0 stars);
/// the warp pipe, its inside its baked dark.
pub const LIVE_PROGRAMS: [(&str, &str); 7] = [
    ("astrostarplate*", "silver_v"),
    ("astrostarplate*", "silver_v(2)"),
    ("astrostarplate*", "silver_v(3)"),
    ("earthenpipe", "EarthenPipeMat_v*"),
    ("astrodomeobservatory", "Telescope_v"),
    ("astrodomeobservatory", "Pointer_v"),
    ("astrodomeobservatory", "Window_v"),
];
/// The Observatory's pipes, one from each dome's star plate to its door. The game draws them unlit, as twice a blend of two registers by
/// their vertices' grey, dark while the dome is shut and bright in the dome's colour once a Grand Star opens it. Polished metal over that
/// colour (LIVE_PROGRAMS), each with a light of its own colour (rt_glow.tsv). Their surface at each draw is
/// runtime/src/render/core/rt_mends.h's: steel while shut, and its glow with its colour.
pub const LIVE_PIPES: [(&str, &str); 1] = [("astrostarplate*", "silver_v(3)")];
pub const LIVE_PIPES_ROUGHNESS: f32 = 0.14;
/// Their light, candela a metre of their length.
pub const LIVE_PIPES_LIGHT: f32 = 60.0;
/// Live brass (RTAAA-043): the Observatory's telescope and the compass star on the floor beside it, whose brass is its
/// vertex colour times its map and a metal sphere map, unlit. Read as a base it is a flat 0.5 grey, so the cook filed it
/// as clear glass and the tracer drew it black. As the star plates' silver: a gloss of metal 1 (LIVE_BRASS_ROUGHNESS:
/// Tier A's polished finish, m15), the F0 its live program's colour. The star was a glow until gold7: a light is left to
/// the game's own picture, so it lay flat on the traced floor and Mario, who stands on it, threw no shadow.
pub const LIVE_BRASS: [(&str, &str); 2] = [("astrodomeobservatory", "Telescope_v"), ("astrodomeobservatory", "Pointer_v")];
pub const LIVE_BRASS_ROUGHNESS: f32 = TIER_A_POLISHED;
/// Live panes (m15): the Observatory's skylight over the telescope, whose colour is its vertex colour times its window
/// map and a metal sphere map, unlit, with nothing modelled behind it. Filed as clear glass at its 0.5 grey read base
/// it showed the black void through it (the same program as the telescope and the compass star). A backed window's
/// crisp clear coat (BACKED_COAT: gloss 0.02, metal 0) over its own live program's colour. It transmits fully, so it
/// takes no painted share (rt_measure: the traced Fresnel mirror alone; at 0.50 a grey veil over the stars, RTAAA-055).
pub const LIVE_PANES: [(&str, &str); 1] = [("astrodomeobservatory", "Window_v")];
/// The cook's read base when a colour is wholly a live program (vertex colour on an unlit channel): no cooked glass of
/// the class rule "blended with a painted reflection or a warp" may hold it, for that glass draws black over nothing
/// (Telescope_v, Pointer_v, Window_v): its family is LIVE_PROGRAMS.
pub const PROGRAM_READ_BASE: &str = "0.50 0.50 0.50";
/// The glass the game drew over its raster until m10, traced clear since (AAA 12-10: no raster row at all): Floater
/// Land's cage pane, a thin pane as its twin in breakablecage.
pub const TRACED_PANES: [(&str, &str); 2] = [("breakablecagel", "gaeasu_v"), ("breakablecage", "gaeasu_v")];
/// Snow Cap's and Space Junk's glass planets' inner warp shell: left out while tracing (spec 4: the traced water sphere
/// and the outer glass are the globe; at ior 1.0 the clear pass read it as air and laid its cyan over the island).
pub const HIDDEN_FILLS: [(&str, &str); 1] = [("lavatransparentplanet", "BackMat")];

/// Seam 5, the lights. The Star Bits inside a crystal cage (starpiecedummy) a Star Bit's glint, candela (100 lit the
/// cage from within as a lamp); the shell's search light under water a headlight (600, a searchlight's, bleached Mario
/// white-mint at L-MTL-shell, 2.11x RT off).
pub const STAR_BITS_IN_CAGE: (f32, f32) = (25.0, 35.0);
/// Each crystal cage's and box's body (CAGE_BODIES) an explicit 0 row of its own in rt_glow.tsv, by material:
/// a model's row (any strength) makes the cook stop reading its emissive layers as sheens (hit_record.rs sheen_layer),
/// so the coin cages keep no model row (their HiLightMat stays a drawn sheen over its body, the m9 bar lk-ice-cage).
pub const CRYSTAL_LAMP_MODELS: [&str; 5] = ["crystalbox", "crystalboxbreak", "crystalcagel", "crystalcagem", "crystalcages"];
pub const SEARCH_LIGHT: (f32, f32) = (40.0, 60.0);
/// The effect classes that are no light (rt_effects.tsv luminance 0): a cartoon mark, an emote, a screen counter or the
/// pointer, a speed line, dust, smoke, water, debris, a shadow's puff, and what is not added to the picture (a mod's word:
/// the game's table leaves no effect out, NO_EFFECT_LEFT_OUT).
pub const NON_LIGHT_EFFECT_CLASSES: [&str; 7] =
    ["mark, emote or screen", "motion streak", "smoke, steam or dust", "water", "debris, shard or leaf", "dark or shadow", "not added to the picture"];
/// The game's rt_effects.tsv leaves no effect out: every row has its class (AAA 12-10), and at least this many of the
/// effects once left out are lights now (fire, flame, lava, sparks, beams, magic, the stars' and the Lumas' lights).
pub const EFFECT_LIGHTS_LEAST: usize = 1300;
/// A bubble emitter (rt_effects.tsv shape bubble, the owner's m16 order 12-11): an effect named for a bubble
/// (BUBBLE_WORD), of class water, whose sprite is a round water ball (BUBBLE_SPRITES) drawn as a billboard: the
/// underwater air bubbles (Mario's, the Penguru's, the fish's, the generators', the Gringill's and Kingfin's), the
/// soap bubbles' breaking and merging, and the bubble a sleeping Mario snores. While tracing the renderer draws each
/// particle as a refractive sphere, not its flat quad. Not a fire inside a bubble (FireBubble's flames, class fire), a
/// wind streak (BigBubblePushWind), or the steam or sand trail an emitter leaves beside its bubbles. No bubble is a
/// light (luminance 0). The sprites are the game's round water balls as their textures show them (m17, each decoded
/// and looked at): mr_mizutama00_i, 01_ia and 03_ia (the soap film), dkm_mizutama_i, IP2_mizutama1_ia. Not
/// test_Bubble00 or mr_steam03_ia (a foam splatter), mr_sand00_ia (a cloud of fine specks, a fizz on one card, not one
/// ball), mr_steam and mr_smoke (puffs), mr_wave01_ia (a ripple), mr_draw00_rgb565 (a film's rainbow) or mr_ring03_i
/// (streaks): those cards stay flat, a sphere would draw a ball where the game draws foam or fizz.
pub const BUBBLE_WORD: &str = "bubble";
pub const BUBBLE_SPRITES: [&str; 5] = ["mr_mizutama00_i", "mr_mizutama01_ia", "mr_mizutama03_ia", "dkm_mizutama_i", "IP2_mizutama1_ia"];
pub const BUBBLE_SHAPE: &str = "bubble";
/// A soap bubble (never under water): a sphere too, on a stage with water as anywhere (rt_particles.h rt_bubbles_traced).
pub const FILM_SHAPE: &str = "film";
pub const BUBBLES_LEAST: usize = 55;

/// The words of an effect's name that make it a mark or the screen's, whatever its class: no light.
pub const NON_LIGHT_EFFECT_WORDS: [&str; 4] = ["HitMark", "Counter", "Pointer", "FileIcon"];
pub const PROGRAM_SATURATED_LEAST: f32 = 0.85;
pub const PROGRAM_SATURATED_SPREAD: f32 = 0.06;
pub const TIER_A: [(&str, &str, Option<u8>); 10] = [
    ("starduststartplanet", "MetalC_v", Some(255)),
    ("starduststartplanet", "MetalE_v", Some(255)),
    ("assemblyblockplanet", "MetalC_v", Some(255)),
    ("assemblyblockplanet", "MetalE_v", Some(255)),
    ("surfingracemaingate", "lambert19_v", Some(1)),
    ("flippanel", "Metal_v", Some(2)),
    ("flippanelplaneta", "Metal_v", Some(2)),
    ("flippanelreverse", "Metal_v", Some(2)),
    ("miniflippanelexgalaxy", "Metal_v", Some(2)),
    ("teresamansionplaneta", "Toge_v", Some(2)),
];

/// Tier B, painted or weathered metal: a satin coat over its art (gloss, metal 0, roughness in TIER_B_ROUGHNESS), its
/// art's own colour and program (hit_record::review_unmetal), never a metal mirror that goes black over dark space.
/// Space Junk's bolts, Buoy Base, Megaleg, the pipes, the Koopa shells, the Topmen's bodies (their eyes a small
/// gloss), the fleet's hulls.
pub const TIER_B: Recipe = Recipe { class: "gloss", roughness: Some(0.32), ior: None, tint_keep: None, body: None };
pub const TIER_B_ROUGHNESS: (f32, f32) = (0.22, 0.42);
/// Tier B's unlit tones (Space Junk's MetalA_v panels: the game shows them the same on every side): painted metal in
/// their art's colour (kind art), lit like any paint (gloss), under a clear coat (shine 1, roughness in
/// TIER_B_ROUGHNESS: the reflections pass traces it, the engine's r40).
pub const TIER_B_COATED: [(&str, &str); 2] = [("starduststartplanet", "MetalA_v"), ("assemblyblockplanet", "MetalA_v")];
/// The bare metals the m8 to m10 rows held as a satin or worn coat to match RT-off, restored (AAA 12-10): class metal,
/// metal 1 (Tier A), each at the spec's roughness, never again a gloss (the invariant NAMED_METAL_WORDS too).
pub const BARE_METALS: [(&str, &str); 32] = [
    ("floaterlandplanet", "redtekkotu_v"),
    ("floaterlandplanet", "whiteneji_v"),
    ("floaterlandplanet", "KillerGunnerMat_v"),
    ("floaterlandplanetlow", "redtekkotu_lod_v"),
    ("tripod*", "FixIron*"),
    ("tripod*", "Iron*"),
    ("tripod*", "MetalBody*"),
    ("tripod*", "ShellMetal*"),
    ("minitrileglv1galaxy", "FixIron*"),
    ("minitrileglv1galaxy", "Iron*"),
    ("minitrileglv1galaxy", "MetalBody*"),
    ("battleshipmoveparts?", "metalfloor_v"),
    ("battleshipmoveparts?", "moveA_metal_v"),
    ("kameckship", "Metal_v"),
    ("lavablackufo*", "BurnMetal"),
    ("minibattleshipgalaxy", "darkmetal_v"),
    ("tetukuri", "Tooth"),
    ("heavensdoor*", "ElectricPartsMat_v"),
    ("cubebubbleex*", "PowerStarKeeperA_0406:metalami_v"),
    ("kirairachain", "KirairaChain_Mat_v"),
    ("heavensdoormiddleplanet", "chain3_v"),
    ("koopabattlemapplanet*", "MetalRingMat_v"),
    ("astroparking", "PlatinumMat_v"),
    ("mechakoopa*", "*Metal_v"),
    ("wanwanrolling*", "WanwanRollingBody*"),
    ("begomanspike*", "BegomanSpike*"),
    ("begomanspring*", "BegomanSpring_m*"),
    ("koopajr*", "*k_tetu0*"),
    ("koopaship*", "*k_tetu0*"),
    ("kameckshiplv1", "k_tetu_S_v*"),
    ("koopajrshipcannon*", "CannonShell_v"),
    ("reversegravitytowerinside", "RefIron_v"),
];
/// Painted metal under a crisp clearcoat (AAA 12-10): gloss, metal 0, roughness in CLEARCOAT_ROUGHNESS, its paint's
/// colour: the warp pipes, the Koopa shells, the Starshroom's hull, Flip-Swap's spiked blocks, Bowser's painted panels.
pub const CLEARCOAT: Recipe = Recipe { class: "gloss", roughness: None, ior: None, tint_keep: None, body: None };
pub const CLEARCOAT_ROUGHNESS: (f32, f32) = (0.12, 0.22);
pub const CLEARCOAT_MEMBERS: [(&str, &str); 16] = [
    ("astrodomeentrance*", "whitemetal_v"),  // the Observatory domes' white shells: white enamel (the owner 12-18)
    ("earthenpipe", "EarthenPipeMat_v"),
    ("waterroadcaveplanet", "dokan1_v"),
    ("koura", "koura_1_v"),
    ("kourashine", "koura_1_v"),
    ("ufokinoko*", "lambert7_v"),
    ("ufokinoko*", "lambert8_v"),
    ("ufokinoko*", "lambert13_v"),
    ("teardropplanet", "lambert13_v"),
    ("sidespikemovestepa", "lambert3_v"),
    ("koopavs1partsrotatemovestep?", "iron_v"),
    ("teardropplanet", "lambert7_v"),
    // Painted, by their maps (the owner 12-18): yellow, riveted cream and white paint, no bare metal.
    ("beamgoroundplanet", "whitemetal_v*"),
    ("seabottomtriplepropeller*", "whitemetal_v*"),
    ("starduststartplanet", "whitenut_v"),
    ("assemblyblockplanet", "whitenut_v"),
];
/// Painted metal, never bare (the owner's m16 order 12-11 and m17 brief, a law of physics, no list): real bare iron,
/// steel and chrome are a low-chroma grey or silver; only gold, brass and copper are warm (hue within WARM_METAL_HUE,
/// the cook's own gold and copper hues, hit_record::metal_kind_of_colour). Any metal (class metal, or a metal of 0.5
/// or more) whose paint, what the game shows of it (hit_record::paint_colour: its maps at their means, its vertex
/// colour at its meshes' mean), is saturated (PAINTED_METAL_SAT_LEAST, at least PAINTED_METAL_VALUE_LEAST bright) in
/// any other hue, or a metal named for its paint's colour (rt_marks.tsv `paint`), is coloured paint over metal: the
/// cook makes it Tier B painted metal (PAINTED_METAL_RULE: gloss, metal 0, satin PAINTED_METAL_ROUGHNESS, its stages'
/// colour and program), never a mirror metal 1. Bowser's blue coin ramp (koopavs1partsspiralroad iron_v) reflected
/// the gold coin pillars like a bowling ball; the JumpBeamer room's blue, red and yellow metal, the Topman spikes and
/// heads, the blue chips and the Bowser-stage steps' painted iron with it. The law runs before the cook guesses a
/// metal's kind (rt_measure.rs finish_reading, before metal_finish): a kind its review row names (gold, silver, ...)
/// and the owner's Tier A choices (TIER_A) stand; a kind the cook guessed from a name or a colour does not.
pub const PAINTED_METAL_SAT_LEAST: f32 = 0.45;
pub const PAINTED_METAL_VALUE_LEAST: f32 = 0.10;
pub const WARM_METAL_HUE: (f32, f32) = (15.0, 65.0);
pub const PAINTED_METAL_ROUGHNESS: f32 = 0.32;
pub const PAINTED_METAL_RULE: &str = "painted metal: a metal whose paint is saturated and not a warm metal's hue (rt_census.rs painted_not_bare)";
/// The least painted metals the cook finds (m16: 50).
pub const PAINTED_METALS_LEAST: usize = 40;

/// Whether a paint (0 to 1) is coloured paint, not a bare metal's own colour: saturated, not near black, and not a warm
/// metal's hue.
pub fn painted_not_bare(paint: [f32; 3]) -> bool {
    let (high, low) = (paint[0].max(paint[1]).max(paint[2]), paint[0].min(paint[1]).min(paint[2]));
    if high < PAINTED_METAL_VALUE_LEAST || high <= 0.0 || (high - low) / high < PAINTED_METAL_SAT_LEAST {
        return false;
    }
    let d = high - low;
    let hue = if high == paint[0] {
        60.0 * ((paint[1] - paint[2]) / d).rem_euclid(6.0)
    } else if high == paint[1] {
        60.0 * ((paint[2] - paint[0]) / d + 2.0)
    } else {
        60.0 * ((paint[0] - paint[1]) / d + 4.0)
    };
    !(WARM_METAL_HUE.0..=WARM_METAL_HUE.1).contains(&hue)
}

/// Whether a record is a metal the painted-metal law reads (painted_not_bare): class metal, or a metal share of half or
/// more on any class but glass, whose metal cell is its back silvering (rt_clear.hlsl: a mirror floor, the Beacon's
/// ring), a pane over silver and never paint over metal. Read as metal, the green ring's silver became a satin gloss.
pub fn under_painted_metal_law(class: super::hit_record::Class, metal: f32) -> bool {
    use super::hit_record::Class;
    class == Class::Metal || (class != Class::Glass && metal >= 0.5)
}

/// Whether a metal stands whatever its paint: of a kind its review row names (METAL_KINDS: 1 to 7; the caller passes
/// the review's kind, never the cook's guess), one of the owner's Tier A, a live program's (LIVE_PROGRAMS: what it wears is
/// one moment of a colour the game sets live, so the star plates read as metal in two domes and as paint in four, by the hue
/// of each dome's star), or the purple coin (PURPLE_COINS: the owner's
/// anodized violet, PURPLE_METAL, RTAAA-040; m17 found the law, run before metal_finish, had made it a gloss of metal 0).
pub fn painted_metal_exempt(model: &str, material: &str, metal_kind: u8) -> bool {
    (1..=7).contains(&metal_kind)
        || TIER_A.iter().any(|(m, n, ..)| m.eq_ignore_ascii_case(model) && *n == material)
        || PURPLE_COINS.iter().any(|(m, n)| m.eq_ignore_ascii_case(model) && *n == material)
        || LIVE_PROGRAMS.iter().any(|(m, n)| super::hit_record::name_matches(m, model) && super::hit_record::name_matches(n, material))
}

pub const PAINTED_OVER_METAL: [(&str, &str, &str); 14] = [
    ("astrodomeentrance*", "whitemetal_v", "the Observatory domes' shells: glossy white enamel over metal, a clearcoat (the owner 12-18: as bare mirror metal they were blotchy chrome, dark space and the seams in them)"),
    ("beamgoroundplanet", "whitemetal_v*", "yellow paint over brushed metal (its map yellowMetalBase): a clearcoat"),
    ("seabottomtriplepropeller*", "whitemetal_v*", "riveted cream paint over metal (its map): a clearcoat"),
    ("hatchwaterplanet*", "orangemetal_v*", "orange paint over metal: a clearcoat, as Buoy Base's hatch planet's near twin"),
    ("hatchwaterplanet*", "redmetal*", "red paint over metal: a clearcoat"),
    ("minioceanfloaterlandgalaxy", "*metal*", "the Observatory's Buoy Base miniature's orange and red paint: a clearcoat"),
    ("ufobattlestage?", "colormetal", "a colour metal: coloured paint over metal, a clearcoat"),
    ("koopavs1partsrotatemovestep?", "iron_v", "blue and yellow paint over iron: a clearcoat (Agent 3, 12-10 14:16)"),
    ("astrobasecenter*", "WhiteMetalMat_v", "the Observatory dome's underside, painted maroon"),
    ("astrobasecenter*", "PinkMetalMat_v", "the Observatory dome's underside, painted magenta bands"),
    ("astrobasecenter*", "PurpleMetalMat_v", "the Observatory dome's underside, painted bands"),
    ("starduststartplanet", "MetalA_v", "Space Junk's painted panels, an unlit tone under a coat (TIER_B_COATED)"),
    ("assemblyblockplanet", "MetalA_v", "Space Junk's painted panels, an unlit tone under a coat (TIER_B_COATED)"),
    ("koopaplatecoin", "MetalMat_v*", "a gold collectible: gloss of metal 0.95 (GOLD_COLLECTIBLES)"),
];
/// Tier B's satin: walls, concrete, marble, a lens, an apple, machine bodies, painted (never bare) metal.
pub const TIER_B_MEMBERS: [(&str, &str); 27] = [
    // Yellow plastic, as its red, green and blue sisters the painted-metal law finds.
    ("mechakoopapartscaterpillar", "lambert40_v"),
    // Megaleg's maroon plating and pipes (m17 audit): painted metal, a satin coat, never the fallback matte.
    ("tripodboss*", "FixMainBody*"),
    ("tripodboss*", "FixPipeA*"),
    ("floaterlandparts?", "meisaiwall_v"),
    ("floaterlandparts?", "conclito_v"),
    ("floaterlandplanet", "akasabiwall_v"),
    ("floaterlandplanet", "azukiwall_v"),
    ("floaterlandplanet", "meisaiwall_v"),
    ("floaterlandplanet", "uradai_v"),
    ("floaterlandplanet", "TochkaMat_v"),
    ("floaterlandplanet", "pasted__conclito_v"),
    ("floaterlandplanetlow", "TochkaMat_lod_v"),
    ("floaterlandplanetlow", "akasabiwall_lod_v"),
    ("floaterlandplanetlow", "azukiwall_lod_v"),
    ("floaterlandplanetlow", "conclito_lod_v"),
    ("floaterlandplanetlow", "meisaiwall_lod_v"),
    ("minibattleshipgalaxy", "lambert1"),
    ("wormeatenplanet", "AppleMat_RedB_v"),
    ("tetukuri", "Body1"),
    ("tetukuri", "Face"),
    ("tetukuri", "FaceColor"),
    ("tetukuri", "Foot"),
    ("tetukuri", "Mayu"),
    ("electricbazooka*", "WaterBazooka*"),
    ("electricbazookabreak", "WBCapsuleFrame_Mat_v"),
    ("icewaterupdownplanet", "Amarb01L_v"),
    ("icewaterupdownplanet", "Surface_093_C_v"),
];

/// Tier C, hero props: a bright glossy coat in the colour the game paints them (gloss, metal 0, metal kind art:
/// hit_record::coat_in_its_sheen, at least COAT_LEAST bright), their art kept, a mild glow of their own (emission, and
/// their rt_glow row a light) so they gleam in space and in shade: Launch Stars, Sling Stars, ? blocks. The coins and
/// the stars are gold metal (GOLD_COLLECTIBLES, TIER_C_PROGRAM).
pub const TIER_C: Recipe = Recipe { class: "gloss", roughness: Some(0.15), ior: None, tint_keep: None, body: None };
pub const TIER_C_MEMBERS: [(&str, &str); 7] = [
    ("coinblock", "FireBarCore_Mat_v"),
    ("coinblock", "Question_Mat_v"),
    ("superspindriver", "lambert2_v*"),
    ("superspindriver", "SpinDriverMat"),
    ("spindriver", "SpinDriverMat"),
    ("itemappearstonespindriver", "SpinDriver_00_v*"),
    ("itemblock", "ItemBlock"),
];
/// Tier C whose colour is its program's (a Power Star's gold, green, red or bronze from the game's live colour
/// registers): gold metal (GOLD_METAL over its program's colour) with its glow, of kind program, so its record keeps the program whatever a rule made its base
/// (rt_measure::keep_program; the census's rule rt_measure::PROGRAM_KEPT). As a metal over its painted reflection Good
/// Egg's capsule star (foostar) traced pink (i58), and as a gloss whose base a rule made its white map, white-pink
/// (m5b): each time its base was not the read one and its program was dropped.
pub const TIER_C_PROGRAM: [(&str, &str); 3] = [("powerstar", "FooMat"), ("foostar", "lambert2_v*"), ("grandstar", "FooMat")];
/// Tier C coats whose colour is their program's (the Launch Star's live gold, pink or green): TIER_C's coat (metal 0),
/// of kind program so the record keeps the program (rt_measure::PROGRAM_KEPT). As kind art its program was dropped, and
/// the Launch Star in Good Egg's capsule (superspindriver, whose materials are named lambert2_v and lambert2_v(2) like
/// the Power Star's) traced its record's white (RTAAA-033, 12-11).
pub const TIER_C_COAT_PROGRAM: [(&str, &str); 1] = [("superspindriver", "lambert2_v*")];
/// A glowing hero prop's or collectible's own glow on screen (Tier C, the gold coins and stars): the screen and a ray add
/// its emission times its art over its record's colour (rt_apply, rt_shade.hlsli rt_hit_material), so the glow is the
/// emission over the record's brightest channel of its colour: TIER_C_GLOW_SHARE, the same for each. The Launch Star's
/// record is its program's register read at 0.5 grey, so its emission 0.5 added its whole colour again and doubled it
/// to a clipped peach-white (RTAAA-033/040, the glow-0 run 12-11: 147 102 60 without, RT off 166 123 63); at 0.25 its
/// share is every other's.
pub const TIER_C_GLOW_SHARE: f32 = 0.5;
pub const TIER_C_GLOW_SHARE_SLACK: f32 = 0.05;
/// The coins' share (GOLD_COLLECTIBLES): under half the others', so the gold's mirror reads through its glow.
pub const COIN_GLOW_SHARE: f32 = 0.23;
/// The gold collectibles (AAA 12-10): gleaming metallic gold, a gloss whose metal cell is GOLD_METAL (the shader's F0
/// the art's gold, or the program's live colour for the stars: TIER_C_PROGRAM), roughness GOLD_ROUGHNESS, their
/// emission and glow kept. The coins of kind art: GOLD_COLLECTIBLES; the stars of kind program: TIER_C_PROGRAM.
pub const GOLD_COLLECTIBLES: [(&str, &str); 3] = [("coin", "lambert3_v"), ("questioncoin", "lambert*"), ("koopaplatecoin", "MetalMat_v*")];
pub const GOLD_METAL: f32 = 0.95;
/// The coins' kind (GOLD_COLLECTIBLES): gold's measured F0 (hit_record::METAL_KINDS), their painted reflection's hue a
/// tint (hit_record::coat_of_kind). As their sheen's hue at the art's brightness they read dark olive-bronze (RTAAA-035).
pub const GOLD_KIND: &str = "gold";
/// Megaleg's hull (its core's MetalBody, near and far): weathered bronze, kind HULL_KIND, its art (Core_Metal, a
/// rust-brown) a tint. By its pale base it took silver near and iron far, a silver mirror of the dark sea (RTAAA-035).
pub const BRONZE_HULLS: [(&str, &str); 1] = [("tripod*", "MetalBody*")];
pub const HULL_KIND: &str = "brass";
pub const GOLD_ROUGHNESS: f32 = 0.14;
/// The purple coin: glossy anodized violet-gold, a gloss of metal PURPLE_METAL at GOLD_ROUGHNESS, kind art.
pub const PURPLE_METAL: f32 = 0.5;
/// The purple coin (PURPLE_METAL): its art of kind art (its star's magenta relief: as a metal-0 coat in its sheen's hue
/// it read one flat blue-violet under the castle's night sky, RTAAA-009), no light of its own (a lamp lit the patch
/// inside its own sun shadow, purple streaks under each coin at night: Agent 3 12-10 02:53).
pub const PURPLE_COINS: [(&str, &str); 1] = [("purplecoin", "lambert3_v")];
/// The purple coin's colour (RTAAA-040): the violet its stage shows (it squares its purple Env5 map, mean 0.60 0.42
/// 0.74), not its sheen's unsquared hue, which read deep indigo in RT and the path tracer alike.
pub const PURPLE_COLOUR: [f32; 3] = [0.76, 0.20, 1.0];
/// The purple coin's own violet glow on screen (m17, the brief's value): an emission, never a light (no rt_glow row:
/// its violet lamp lit the patch inside each coin's own shadow at the castle's night, RTAAA-009).
pub const PURPLE_EMISSION: [f32; 3] = [0.35, 0.12, 0.45];

/// Lumas and Polari: soft and matte (dielectric, roughness in SOFT_ROUGHNESS, metal 0), never a mirror or a coat.
pub const SOFT: Recipe = Recipe { class: "dielectric", roughness: Some(0.8), ior: None, tint_keep: None, body: None };
pub const SOFT_ROUGHNESS: (f32, f32) = (0.75, 0.85);
/// Polari (the owner, m12 audit 12-10, RTAAA-021): the Observatory's (butler, his model where Rosalina stands) and the
/// one in the stages (ticojii), deep dark chocolate-brown, a colour of POLARI_HUE at a saturation
/// of at least POLARI_SATURATION and a value of at most POLARI_VALUE_MOST (his program's register cooks a pale
/// stand-in, which read light grey).
pub const POLARIS: [(&str, &str); 2] = [("butler", "Body1_v"), ("ticojii", "Body1_v")];
pub const POLARI_HUE: (f32, f32) = (15.0, 35.0);
pub const POLARI_SATURATION: f32 = 0.45;
pub const POLARI_VALUE_MOST: f32 = 0.12;
/// Falling water's splash foam: wet, with a sheen, roughness in FOAM_ROUGHNESS (the owner, m12 audit 12-10: at 1.0
/// it read as chalk).
pub const FOAM_SPLASHES: [(&str, &str); 4] = [
    ("heavenlybeachplanetwater", "ExFallMatSplash_v"),
    ("reversekingdomplanet", "taki_ike_v"),
    ("twinfalllakeplanet", "taki_v"),
    ("twinfalllakeplanetlow", "taki_v"),
];
pub const FOAM_ROUGHNESS: (f32, f32) = (0.35, 0.45);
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
/// The census's character family's pairs that are metal (patterns as the families'), and why (the census names a family
/// by its model's look: a planet's spikes or an airship's iron can fall in it).
pub const CHARACTER_METALS: [(&str, &str, &str); 9] = [
    ("tamakoro", "FaceMat_v", "the star ball's glass has a gold coat"),
    ("teresamansionplaneta", "Toge_v", "Boo's Boneyard planet's spikes: bare metal (RTQA-023, Tier A), not a character"),
    ("begomanspike*", "BegomanSpike*", "the spiked Topman's metal top, rim and spikes (AAA 12-10)"),
    ("wanwanrolling*", "WanwanRollingBody*", "the Chain Chomp's iron ball (AAA 12-10)"),
    ("koopajr*", "KoopaJrShip0201:k_tetu*", "Bowser Jr.'s airship's iron plates (k_tetu: tetsu, iron)"),
    ("koopajr*", "KoopaShipB_0508:k_tetu*", "Bowser Jr.'s airship's iron plates"),
    ("koopajr*", "k_tetu*", "Bowser Jr.'s airship's iron plates"),
    ("koopaship*", "*k_tetu*", "Bowser's airship's iron plates"),
    ("kameckshiplv1", "k_tetu_S_v*", "Kamek's airship's iron plates"),
];

/// Shimmer: honey a liquid-gold luster (gloss, roughness at most 0.12); Sweet Sweet's candy glossy (at most 0.2);
/// Bonefin's volcano lava self-lit orange-red with its light spilling warm on the rock (LAVA_GLOWS); Good Egg's
/// capsule lamps warm accents of ACCENT_LAMP candela each.
pub const HONEY: [(&str, &str); 5] = [
    ("beewallclimbplaneta", "honey_v_x"),
    ("beewallclimbplanetb", "honey_01_v"),
    ("beewallclimbplanetc", "honey_00_v"),
    ("foresthomeplanet", "honey_v"),
    ("honeyqueenplanet", "honey_v"),
];
/// The honey the game paints flat (its map lit, no sheen stage): Honeyclimb's plain honey beside the rippled and the low
/// models'. No row polishes it: a gloss of 0.1 over its map washed the ripples out and lifted it 1.34x RT off
/// (L-STG-honey, m4 1.02, when its class was its own).
pub const HONEY_PLAIN: [(&str, &str); 6] = [
    ("beewallclimbplanetb", "honey_02_v"),
    ("beewallclimbplanetc", "honey_01_v"),
    ("beewallclimbplanetalow", "honey_v"),
    ("beewallclimbplanetblow", "honey_02_v"),
    ("beewallclimbplanetclow", "honey_04_v"),
    ("honeyqueenplanetlow", "honey_04_v"),
];
pub const CANDY: [(&str, &str); 1] = [("choconveyorplanetb*", "color_v*")];
pub const LAVA: [(&str, &str); 1] = [("submarinevolcanoinside", "LavaUnderGorund_v")];
pub const LAVA_GLOWS: [&str; 2] = ["submarinevolcanoinside/lavaundergorund_v", "submarinevolcanobigcolumn/bigcalamop_mat_v"];
/// Good Egg's capsule lamps and its inside's lamps (CAPSULE_LAMPS): warm accents of ACCENT_LAMP candela each (AAA 12-10:
/// the inside lit physically by its own lamps, no flat unlit row).
pub const ACCENT_LAMPS: &str = "reversegravityroomplanet/";
pub const CAPSULE_LAMPS: [&str; 2] = ["reversegravitytowerinside/downglight", "reversegravitytowerinside/lambert39"];
pub const ACCENT_LAMP: (f32, f32) = (80.0, 150.0);
/// The capsule's two lamps (CAPSULE_LAMPS), each CAPSULE_LAMP candela: each is one large mesh of many fixtures (bounds
/// about 1800 x 3250 x 1800), which the engine lights as a chain of lamps, one a fixture, each scaled by 2 x its radius
/// in metres (about 0.5 at 25 units). At 150 a lamp the 32-metre tower beside outdoor daylight stayed dark (RTAAA-033,
/// 12-11).
pub const CAPSULE_LAMP: f32 = 450.0;
/// Rock with lava in it, one material (traced hot: HIT2_HOT_HUE): lit as rock, its hot texels self-lit, emission over 0.
pub const HOT_ROCK: [(&str, &str); 1] = [("submarinevolcanobigcolumn", "BigCalamOp_Mat_v")];

/// Insides the game draws unlit at their painted colour with no light of their own in the tracer's scene: painted of kind
/// art (rt_measure::painted_as_art), shown as the game draws them, never relit (Good Egg's capsule inside, relit by the
/// night sky and the tower's shadows, read 0.34 for the game's 0.71, hue 199 for 157), and the white room's light
/// stream (a ray of light, relit as a surface); and the drifting backdrop rocks the game draws unlit (Asteroid_v, set 3:
/// their art carries its own lit side; relit, the side the eye sees, turned from the sun, took the space sky's navy
/// alone: one flat blue, RTAAA-014, Agent 3 12-10 03:16). All six Asteroid_v models: asteroida, asteroidc and
/// asteroidclow read lit in their file's colour channel, but at the launch stop the game draws every asteroid_v unlit
/// (engine log d150, 359 items: "set 3, unlit"), and with only the other three shown as drawn the frame did not move
/// (Agent 3 12-10 05:09): the rocks in view are these.
pub const UNLIT_INSIDES: [(&str, &str); 1] = [
    // The drifting backdrop rocks (asteroid*/Asteroid_v) are out: lit like every other surface.
    ("whiteroom", "LiughtStreamMat_v"),
];

/// Lit physically, never a flat unlit row (AAA 12-10): Good Egg's capsule inside (by its lamps, CAPSULE_LAMPS) and every
/// Gearmo's painted body: dielectric, metal 0, their program's colour kept (kind program). A Gearmo's body is C0 plus its
/// atlas times its lit colour, and C0 is set per Gearmo by its colour animation (pink, yellow, the garbage one's): only the
/// live program carries it. A fixed colour row painted Sky Station's yellow Gearmo maroon (RTAAA-046, m15). The tracer
/// reads that shape, C0 + lerp(black, map, light), at full light (rt_common.hlsli), so the atlas stays.
pub const LIT_PAINT: [(&str, &str); 8] = [
    ("reversegravitytowerinside", "lambert2_v"),
    ("reversegravitytowerinside", "lambert4_v"),
    ("reversegravitytowerinside", "lambert5_v"),
    ("reversegravitytowerinside", "lambert6_v"),
    ("reversegravitytowerinside", "blinn3_v"),
    ("reversegravitytowerinside", "blinn8_v"),
    ("reversegravitytowerinside", "MapColor00002_v"),
    ("reversegravitytowerinside", "CollOp_MapColor00001_v"),
];
/// Coats over a live program's colour (m17): a gloss of metal 0 at its roughness that keeps its program (kind program,
/// rt_measure::PROGRAM_KEPT), lit physically, never a flat unlit row. Every Gearmo's body (its C0 set per Gearmo by its
/// colour animation, so only the live program carries it, RTAAA-046) a painted robot's satin coat, as Tier B's (it was
/// dielectric 0.45 under LIT_PAINT); the clam's shell and its inside a polished nacre.
pub const PROGRAM_COATS: [(&str, &str, f32); 6] = [
    ("caretaker", "BodyMat_v", 0.32),
    ("caretakerlow", "BodyMat_v", 0.32),
    ("caretakermiddle", "BodyMat_v", 0.32),
    ("caretakergarbage", "BodyMat_v", 0.32),
    ("shellfish", "ShellFishBody_m_v*", 0.20),
    ("shellfish", "ShellFishBodyUra_m1_v*", 0.20),
];
/// Gearmo's head (caretaker, near and far; RTAAA-041, RTQA-010): BodyMat2_v, the painted face and the gear crown, in the
/// body's atlas (Caretaker). Its C0 is black on every Gearmo (no colour of its own to carry), and as a bare metal it was a
/// chrome dome with the eyes floating in it: lit paint whose colour is the atlas under the cream face ATLAS_PAINT_FACE (RT
/// off's 248 245 218); the gear stays dark by its own map. Never a bare metal: a painted face is paint. The body is
/// LIT_PAINT, its live colour kept.
pub const ATLAS_PAINT: [(&str, &str); 3] = [
    ("caretaker", "BodyMat2_v"),
    ("caretakerlow", "BodyMat2_v"),
    ("caretakermiddle", "BodyMat2_v"),
];
pub const ATLAS_PAINT_ROUGHNESS: f32 = 0.45;
pub const ATLAS_PAINT_FACE: [f32; 3] = [1.0, 0.98, 0.88];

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
