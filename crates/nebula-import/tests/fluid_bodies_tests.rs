//! The fluid body cook (cook/fluid_bodies.rs, audit 03 §5.1 and §11): its registry's classes (T10), Snow Cap's
//! visual globe (T13), the zones and models no stage places (T14), each with the fault it must refuse, on stages built
//! here from the game's own table forms. The disc census, `disc_census_counts_every_stage`, cooks a real disc: run it
//! with NEBULA_FLUID_DISC=<image or extraction> and --ignored.

use nebula_import::cook::fluid_bodies::*;
use nebula_import::cook::fluid_pack;
use nebula_import::cook::table::TableIr;
use serde_json::{json, Value};
use std::collections::HashMap;
use std::rc::Rc;

// ---------------------------------------------------------------------------------------------------------------
// A stage built here.

#[derive(Default)]
struct Fake {
    stages: HashMap<String, Rc<StageTables>>,
    objects: HashMap<String, Rc<ObjectData>>,
    scenes: Option<Rc<TableIr>>,
}

impl FluidSource for Fake {
    fn stage(&mut self, name: &str) -> anyhow::Result<Option<Rc<StageTables>>> {
        Ok(self.stages.get(&name.to_ascii_lowercase()).cloned())
    }
    fn scenarios(&mut self, _: &str) -> anyhow::Result<Option<Rc<TableIr>>> {
        Ok(self.scenes.clone())
    }
    fn object(&mut self, name: &str, _: &Registry) -> anyhow::Result<Option<Rc<ObjectData>>> {
        Ok(self.objects.get(&name.to_ascii_lowercase()).cloned())
    }
}

/// A placement table from rows of the game's columns (floats where the game's are).
fn table(rows: &[Value]) -> TableIr {
    let columns = json!({
        "name": "string", "l_id": "int", "pos_x": "float", "pos_y": "float", "pos_z": "float",
        "dir_x": "float", "dir_y": "float", "dir_z": "float", "scale_x": "float", "scale_y": "float", "scale_z": "float",
        "Obj_arg0": "int", "CommonPath_ID": "int"
    });
    let full: Vec<Value> = rows
        .iter()
        .map(|r| {
            let mut o = json!({
                "l_id": 0, "pos_x": 0.0, "pos_y": 0.0, "pos_z": 0.0, "dir_x": 0.0, "dir_y": 0.0, "dir_z": 0.0,
                "scale_x": 1.0, "scale_y": 1.0, "scale_z": 1.0, "Obj_arg0": -1, "CommonPath_ID": -1
            });
            for (k, v) in r.as_object().unwrap() {
                o[k] = v.clone();
            }
            o
        })
        .collect();
    TableIr::from_json(json!({ "columns": columns, "rows": full }).to_string().as_bytes()).unwrap()
}

fn row(name: &str, l_id: i64, pos: [f64; 3], scale: [f64; 3]) -> Value {
    json!({ "name": name, "l_id": l_id, "pos_x": pos[0], "pos_y": pos[1], "pos_z": pos[2], "scale_x": scale[0], "scale_y": scale[1], "scale_z": scale[2] })
}

impl Fake {
    fn stage_tables(&mut self, name: &str, tables: &[(&str, Vec<Value>)]) {
        let mut st = StageTables::default();
        for (path, rows) in tables {
            st.tables.insert(path.to_string(), table(rows));
        }
        self.stages.insert(name.to_ascii_lowercase(), Rc::new(st));
    }
    fn add_object(&mut self, name: &str, models: &[(&str, Vec<MaterialMesh>)], collision: Vec<[V3; 3]>) {
        let mut d = ObjectData::default();
        for (stem, meshes) in models {
            d.model_files.insert(stem.to_string());
            d.meshes.insert(stem.to_string(), meshes.clone());
        }
        d.collision = collision;
        self.objects.insert(name.to_ascii_lowercase(), Rc::new(d));
    }
}

/// A flat square of `size` at height y, as two triangles.
fn square(material: &str, centre: [f32; 3], size: f32) -> MaterialMesh {
    let h = size / 2.0;
    let [x, y, z] = centre;
    let (a, b, c, d) = ([x - h, y, z - h], [x + h, y, z - h], [x + h, y, z + h], [x - h, y, z + h]);
    MaterialMesh { name: material.into(), triangles: vec![[a, b, c], [a, c, d]], uvs: vec![[[0.0, 0.0], [1.0, 0.0], [1.0, 1.0]], [[0.0, 0.0], [1.0, 1.0], [0.0, 1.0]]] }
}

/// A sheet of a fall facing z: `w` wide from `top` down to `foot`, its rows each a pair of triangles.
fn sheet(material: &str, centre: [f32; 2], w: f32, top: f32, foot: f32, rows: usize) -> MaterialMesh {
    let ([x, z], h) = (centre, w / 2.0);
    let (mut triangles, mut uvs) = (Vec::new(), Vec::new());
    for r in 0..rows {
        let y = |r: usize| top + (foot - top) * r as f32 / rows as f32;
        let (a, b, c, d) = ([x - h, y(r), z], [x + h, y(r), z], [x + h, y(r + 1), z], [x - h, y(r + 1), z]);
        triangles.extend([[a, b, c], [a, c, d]]);
        uvs.extend([[[0.0, 0.0], [1.0, 0.0], [1.0, 1.0]], [[0.0, 0.0], [1.0, 1.0], [0.0, 1.0]]]);
    }
    MaterialMesh { name: material.into(), triangles, uvs }
}

/// A ball of radius r as an octahedron (eight triangles).
fn ball(material: &str, centre: [f32; 3], r: f32) -> MaterialMesh {
    let [x, y, z] = centre;
    let p = [[x + r, y, z], [x - r, y, z], [x, y + r, z], [x, y - r, z], [x, y, z + r], [x, y, z - r]];
    let mut triangles = Vec::new();
    for &a in &[0usize, 1] {
        for &b in &[2usize, 3] {
            for &c in &[4usize, 5] {
                triangles.push([p[a], p[b], p[c]]);
            }
        }
    }
    let uvs = vec![[[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]]; triangles.len()];
    MaterialMesh { name: material.into(), triangles, uvs }
}

fn floor(y: f32, size: f32) -> Vec<[V3; 3]> {
    let h = size / 2.0;
    let (a, b, c, d) = ([-h, y, -h], [h, y, -h], [h, y, h], [-h, y, h]);
    vec![[a, b, c], [a, c, d]]
}

/// The registry's text with one row's cells changed (by model and material), for a planted fault.
fn registry_with(model: &str, material: &str, cells: &[(usize, &str)]) -> String {
    let mut found = false;
    let out: Vec<String> = REGISTRY
        .lines()
        .map(|l| {
            let mut c: Vec<String> = l.split('\t').map(str::to_string).collect();
            if c.len() >= 2 && c[0] == model && c[1] == material {
                found = true;
                for (i, v) in cells {
                    c[*i] = v.to_string();
                }
            }
            c.join("\t")
        })
        .collect();
    assert!(found, "planted fault: {model} {material} is not a row");
    out.join("\n")
}

// ---------------------------------------------------------------------------------------------------------------
// T10: six classes, each from its row, never from a name.

/// The classifier the registry replaces: a class from the words in the names. Planted only to be refused.
fn class_by_name(model: &str, material: &str) -> &'static str {
    let both = format!("{model} {material}").to_ascii_lowercase();
    if both.contains("lava") || both.contains("magma") {
        "Lava"
    } else if both.contains("honey") {
        "Honey"
    } else if both.contains("numa") {
        "Toxic"
    } else if both.contains("sand") {
        "Quicksand"
    } else if both.contains("mud") {
        "Mud"
    } else {
        "Water"
    }
}

#[test]
fn t10_every_fluid_class_is_its_own_and_never_a_name() {
    let r = Registry::shipped().unwrap();
    let class = |m: &str, t: &str| r.lookup(m, t).and_then(|row| row.class);
    assert_eq!(class("lavamazecubeplanet", "TopWaterMat_v"), Some(FluidClass::Water), "lava in the name, water in the material");
    assert_eq!(class("trialbubblesplanet", "numa_v"), Some(FluidClass::Toxic));
    assert_eq!(class("lavahomeplanet", "LavaMat_v"), Some(FluidClass::Lava));
    assert_eq!(class("honeyqueenplanet", "honey_v"), Some(FluidClass::Honey));
    assert_eq!(class("sandstreamsmallplanet", "QuickSandMat_v"), Some(FluidClass::Quicksand));
    assert_eq!(class("peanutmudplanet", "MudMat_v"), Some(FluidClass::Mud));
    for (m, t) in [("heavenlybeachplanetwater", "GxCupMat"), ("oceanringplanet", "Tube2_v"), ("oceanringplanet", "TubuOut_v")] {
        let row = r.lookup(m, t).unwrap();
        assert_eq!((row.class, row.role), (None, Role::Solid), "{m} {t} is an opaque solid, not water");
    }
    for c in CLASSES {
        assert!(r.rows.iter().any(|row| row.class == Some(c) && row.role == Role::Surface), "{} has a surface", c.name());
    }
    // Each class's medium is its own: a lava row given the sea's optics does not parse.
    let fault = registry_with("lavahomeplanet", "LavaMat_v", &[(5, "sea")]);
    let e = Registry::parse(&fault).unwrap_err().to_string();
    assert!(e.contains("Lava row with the Water medium"), "{e}");

    // Planted fault 1: the Gusty Garden pool classed by its model's name.
    let fault = registry_with("lavamazecubeplanet", "TopWaterMat_v", &[(2, "Lava"), (5, "lava"), (6, "-")]);
    let e = Registry::parse(&fault).unwrap().verify().unwrap_err().to_string();
    assert!(e.contains("lavamazecubeplanet TopWaterMat_v") && e.contains("pinned Water"), "{e}");
    // Planted fault 2: every fluid row classed by its names.
    let named: Vec<String> = REGISTRY
        .lines()
        .map(|l| {
            let mut c: Vec<String> = l.split('\t').map(str::to_string).collect();
            if c.len() >= 7 && !l.starts_with('#') && c[0] != "model" && c[2] != "none" {
                let k = class_by_name(&c[0], &c[1]);
                c[2] = k.into();
                c[5] = match k {
                    "Lava" => "lava",
                    "Honey" => "honey",
                    "Toxic" => "toxic",
                    "Quicksand" => "quicksand",
                    "Mud" => "mud",
                    _ => c[5].as_str(),
                }
                .to_string();
                if k != "Water" {
                    c[6] = "-".into();
                }
            }
            c.join("\t")
        })
        .collect();
    let named = named.join("\n");
    let parsed = Registry::parse(&named);
    let refused = match parsed {
        Err(e) => e.to_string(),
        Ok(reg) => reg.verify().unwrap_err().to_string(),
    };
    assert!(refused.contains("TopWaterMat_v") || refused.contains("medium"), "{refused}");

    // A cooked body takes the row's class: a planet named lava gives a water pool.
    let mut f = Fake::default();
    f.stage_tables("CosmosGardenGalaxy", &[("jmp/placement/common/objinfo", vec![row("LavaMazeCubePlanet", 57, [-440.0, 3190.0, -200.0], [1.0; 3])])]);
    f.add_object("LavaMazeCubePlanet", &[("lavamazecubeplanet", vec![square("TopWaterMat_v", [0.0, 100.0, 0.0], 800.0), square("LeefMat_v", [0.0, 0.0, 0.0], 800.0)])], floor(-200.0, 2000.0));
    let s = cook_stage(&mut f, &r, "CosmosGardenGalaxy").unwrap();
    assert_eq!(s.bodies.len(), 1);
    assert_eq!((s.bodies[0].kind, s.bodies[0].class), (BodyKind::Pool, FluidClass::Water));
    assert!((s.bodies[0].origin[1] - 3290.0).abs() < 1e-3, "{:?}", s.bodies[0].origin);
}

// ---------------------------------------------------------------------------------------------------------------
// T13: Snow Cap's globe.

fn snow_cap(f: &mut Fake, extra_areas: Vec<Value>) {
    f.stage_tables(
        "SnowCapsuleGalaxy",
        &[
            ("jmp/placement/common/stageobjinfo", vec![row("SnowCapsuleZone", 0, [0.0; 3], [1.0; 3])]),
            ("jmp/placement/common/objinfo", vec![row("AuroraSky", 0, [0.0; 3], [1.0; 3]), row("LavaTransparentPlanet", 3, [3070.0, 6070.0, 6470.0], [1.0; 3])]),
            ("jmp/placement/common/areaobjinfo", { let mut a = vec![row("ViewGroupCtrlCube", 0, [0.0; 3], [1.0; 3])]; a.extend(extra_areas); a }),
        ],
    );
    f.stage_tables("SnowCapsuleZone", &[("jmp/placement/common/objinfo", vec![row("SnowCapsulePlanet", 0, [0.0; 3], [1.0; 3])])]);
    f.add_object(
        "LavaTransparentPlanet",
        &[
            ("lavatransparentplanet", vec![ball("FaceMat", [0.0; 3], 550.0), ball("BackMat", [0.0; 3], 543.0), ball("RingMat_v", [0.0; 3], 560.0)]),
            ("lavatransparentplanetlow", vec![ball("FaceMat", [0.0; 3], 550.0)]),
        ],
        vec![],
    );
    f.add_object("SnowCapsulePlanet", &[("snowcapsuleplanet", vec![square("shiba_v", [0.0; 3], 4000.0)])], floor(0.0, 4000.0));
}

#[test]
fn t13_snow_cap_globe_is_a_visual_body_with_no_physics_owner() {
    let r = Registry::shipped().unwrap();
    let mut f = Fake::default();
    snow_cap(&mut f, vec![]);
    let s = cook_stage(&mut f, &r, "SnowCapsuleGalaxy").unwrap();
    assert_eq!(s.bodies.len(), 1, "one body: the globe, not a pool, and its low model no second body");
    let g = &s.bodies[0];
    assert_eq!((g.kind, g.class, g.medium.name), (BodyKind::Globe, FluidClass::Water, "globe"));
    assert!(g.physics.is_empty(), "no water area holds it: Mario cannot swim in Snow Cap");
    assert_eq!(g.waves, 0.0, "a globe has no waves");
    assert_eq!(g.model, "lavatransparentplanet", "FaceMat of the high model is the interface");
    assert_eq!(g.lods, vec!["lavatransparentplanetlow".to_string()], "the low model is the same body at distance");
    assert!((g.origin[1] - 6070.0).abs() < 1e-3);
    assert!(s.depth_desktop.is_empty(), "a ball has no bed field");
    let warp: Vec<_> = s.suppressed.iter().filter(|x| x.material == "BackMat").collect();
    assert_eq!(warp.len(), 1);
    assert_eq!(warp[0].role, Role::Warp, "BackMat's lens warp is deleted");
    assert!(!s.suppressed.iter().any(|x| x.material == "RingMat_v"), "the opaque ring stays the model's");
    let tsv = bodies_tsv(&s);
    assert!(tsv.lines().any(|l| l.starts_with("body\t0\tGlobe\t-\tWater\tglobe")), "{tsv}");
    // The clarity is the stage's (rt_stages.tsv: Snow Cap's 3200), scaled into the globe's optics.
    assert_eq!(s.clarity, stage_clarity("SnowCapsuleGalaxy").unwrap());

    // The check sees an owner when there is one: a WaterSphere around the globe holds it.
    let mut f = Fake::default();
    snow_cap(&mut f, vec![row("WaterSphere", 9, [3070.0, 6070.0, 6470.0], [1.2; 3])]);
    let s = cook_stage(&mut f, &r, "SnowCapsuleGalaxy").unwrap();
    let globe = s.bodies.iter().find(|b| b.kind == BodyKind::Globe).unwrap();
    let area = s.bodies.iter().position(|b| b.kind == BodyKind::AreaSphere).unwrap();
    assert_eq!(globe.physics, vec![area]);

    // Planted fault: BackMat kept as the globe's surface.
    let fault = registry_with("lavatransparentplanet", "BackMat", &[(3, "surface")]);
    let e = Registry::parse(&fault).unwrap().verify().unwrap_err().to_string();
    assert!(e.contains("lavatransparentplanet BackMat") && e.contains("pinned Water warp Globe"), "{e}");
}

// ---------------------------------------------------------------------------------------------------------------
// T14: a zone no StageObjInfo places, and a model no stage places.

fn good_egg(f: &mut Fake) {
    f.stage_tables(
        "EggStarGalaxy",
        &[("jmp/placement/common/stageobjinfo", vec![row("DropOfWaterZone", 12, [1000.0, 0.0, 0.0], [1.0; 3])]), ("jmp/placement/common/objinfo", vec![row("ScenarioStarter", 0, [0.0; 3], [1.0; 3])])],
    );
    // The scenario's ZoneList: its 18th zone is TwinFallLakeZone (the game never makes it).
    f.stage_tables("EggStarGalaxyScenario", &[("jmp/zonelist", vec![row("DropOfWaterZone", 0, [0.0; 3], [1.0; 3]), row("TwinFallLakeZone", 17, [0.0; 3], [1.0; 3])])]);
    f.stage_tables("DropOfWaterZone", &[("jmp/placement/common/objinfo", vec![row("OceanSphere", 4, [0.0, 500.0, 0.0], [10.0; 3])])]);
    f.stage_tables("TwinFallLakeZone", &[("jmp/placement/common/objinfo", vec![row("TwinFallLakePlanet", 0, [0.0; 3], [1.0; 3])])]);
    f.add_object(
        "TwinFallLakePlanet",
        &[("twinfalllakeplanet", vec![square("mizu_shita_v_x", [0.0, 0.0, 0.0], 3000.0), sheet("taki_v_x", [0.0, 0.0], 400.0, 900.0, 100.0, 2)])],
        floor(-300.0, 4000.0),
    );
}

/// The planted fault: a source that hands the cook a stage whose zones are its scenario's ZoneList, as a walker
/// that read ZoneList would.
struct ZoneListWalk(Fake);

impl FluidSource for ZoneListWalk {
    fn stage(&mut self, name: &str) -> anyhow::Result<Option<Rc<StageTables>>> {
        let Some(own) = self.0.stage(name)? else { return Ok(None) };
        let Some(scenario) = self.0.stage(&format!("{name}Scenario"))? else { return Ok(Some(own)) };
        let mut st = (*own).clone();
        st.tables.insert("jmp/placement/common/stageobjinfo".into(), scenario.tables["jmp/zonelist"].clone());
        Ok(Some(Rc::new(st)))
    }
    fn object(&mut self, name: &str, r: &Registry) -> anyhow::Result<Option<Rc<ObjectData>>> {
        self.0.object(name, r)
    }
}

#[test]
fn t14_unplaced_zones_and_unplaced_models_are_refused() {
    let r = Registry::shipped().unwrap();
    let mut f = Fake::default();
    good_egg(&mut f);
    let s = cook_stage(&mut f, &r, "EggStarGalaxy").unwrap();
    assert_eq!(s.bodies.len(), 1, "Good Egg's water is DropOfWaterZone's OceanSphere alone");
    assert_eq!(s.bodies[0].kind, BodyKind::Sphere);
    assert!((s.bodies[0].size[0] - 1000.0).abs() < 1e-3, "radius 100 x scale_x");
    assert!((s.bodies[0].origin[0] - 1000.0).abs() < 1e-3 && (s.bodies[0].origin[1] - 500.0).abs() < 1e-3, "through the zone's matrix");
    assert!(!s.zone_names().contains("TwinFallLakeZone"));
    verify_zones(&mut f, &s).unwrap();

    // Planted fault: zones from the ZoneList. The cook then has the lake, and the zone check refuses it.
    let mut walk = ZoneListWalk(Fake::default());
    good_egg(&mut walk.0);
    let wrong = cook_stage(&mut walk, &r, "EggStarGalaxy").unwrap();
    assert!(wrong.zone_names().contains("TwinFallLakeZone"), "the planted walk does read the ZoneList");
    let e = verify_zones(&mut f, &wrong).unwrap_err().to_string();
    assert!(e.contains("TwinFallLakeZone") && e.contains("no StageObjInfo row"), "{e}");

    // Bigmouth's J-shaped planet: a stage that places it is refused.
    let mut f = Fake::default();
    f.stage_tables("FishTunnelGalaxy", &[("jmp/placement/common/objinfo", vec![row("OceanJShapePlanet", 1, [0.0; 3], [1.0; 3])])]);
    f.add_object("OceanJShapePlanet", &[("oceanjshapeplanet", vec![square("Water00_v", [0.0; 3], 1000.0)])], vec![]);
    let e = cook_stage(&mut f, &r, "FishTunnelGalaxy").unwrap_err().to_string();
    assert!(e.contains("oceanjshapeplanet") && e.contains("no stage places"), "{e}");

    // And a registry that calls it a placed surface finds no stage reaching it.
    let fault = registry_with("oceanjshapeplanet", "Water00_v", &[(3, "surface")]);
    let fr = Registry::parse(&fault).unwrap();
    let mut f = Fake::default();
    good_egg(&mut f);
    let census = cook_all(&mut f, &fr, &["EggStarGalaxy"]).unwrap();
    assert!(census.unreached.iter().any(|(_, m)| m == "oceanjshapeplanet"), "{:?}", census.unreached);
}

// ---------------------------------------------------------------------------------------------------------------
// Falls: each sheet of a material is a body with its own lip.

#[test]
fn two_falls_of_one_material_have_a_lip_each() {
    // Beach Bowl's: an upper fall, and a wider lower one in front of it, one material; the lower one in two layers.
    let mut both = sheet("ExFallMatSplash_v", [0.0, -10000.0], 800.0, 1496.0, 700.0, 4);
    for part in [sheet("", [0.0, -2800.0], 3000.0, 900.0, 250.0, 3), sheet("", [0.0, -2790.0], 2000.0, 880.0, 300.0, 1)] {
        both.triangles.extend(part.triangles);
        both.uvs.extend(part.uvs);
    }
    let up = [0.0, 1.0, 0.0];
    let sheets = sheets_of(&both.triangles, up);
    assert_eq!(sheets, vec![(8..16).collect::<Vec<_>>(), (0..8).collect()], "the larger first; two layers of one fall are one sheet");
    // The skirt where the upper one lands, level and 300 units out of it: no fall of its own, the upper one's.
    let mut skirted = both.triangles.clone();
    skirted.extend(square("", [0.0, 690.0, -9500.0], 400.0).triangles);
    assert_eq!(sheets_of(&skirted, up), vec![(8..16).collect::<Vec<_>>(), (0..8).chain(16..18).collect()]);
    // The cup's level water from the upper one's foot to the lower one's lip, corners shared with both: still two.
    let (a, b, c, d) = ([-400.0, 700.0, -10000.0], [400.0, 700.0, -10000.0], [1500.0, 900.0, -2800.0], [-1500.0, 900.0, -2800.0]);
    let mut joined = both.triangles.clone();
    joined.extend([[a, b, c], [a, c, d]]);
    let split = sheets_of(&joined, up);
    assert_eq!(split.len(), 2, "{split:?}");
    assert!((8..16).all(|i| split[0].contains(&i)) && (0..8).all(|i| split[1].contains(&i)), "{split:?}");
    // Level water alone is one.
    assert_eq!(sheets_of(&floor(0.0, 100.0), up), vec![vec![0, 1]]);

    let mut f = Fake::default();
    f.stage_tables("HeavenlyBeachGalaxy", &[("jmp/placement/common/objinfo", vec![row("HeavenlyBeachPlanet", 2, [0.0; 3], [1.0; 3])])]);
    let river = square("DxFallMat_v_x", [0.0, 900.0, -4000.0], 2000.0);
    f.add_object("HeavenlyBeachPlanet", &[("heavenlybeachplanetwater", vec![river, both])], floor(-2000.0, 16000.0));
    let s = cook_stage(&mut f, &Registry::shipped().unwrap(), "HeavenlyBeachGalaxy").unwrap();
    let falls: Vec<_> = s.bodies.iter().filter(|b| b.kind == BodyKind::Fall).collect();
    assert_eq!(falls.iter().map(|b| b.label.as_str()).collect::<Vec<_>>(), ["main", "main.2"]);
    let ribbons: Vec<_> = falls.iter().map(|b| b.fall.as_ref().unwrap()).collect();
    assert_eq!((ribbons[0].lip[0][1], ribbons[0].lip[0][2], ribbons[0].drop, ribbons[0].width), (900.0, -2800.0, 650.0, 3000.0));
    assert_eq!((ribbons[1].lip[0][1], ribbons[1].lip[0][2], ribbons[1].drop, ribbons[1].width), (1496.0, -10000.0, 796.0, 800.0));
    // One corner 40 units over the rest of the lower one's lip: the lip is still its whole width.
    let mut peaked = sheet("ExFallMatSplash_v", [0.0, -2800.0], 3000.0, 900.0, 250.0, 3);
    let corner = peaked.triangles.iter().flatten().copied().max_by(|p, q| p[1].total_cmp(&q[1])).unwrap();
    for p in peaked.triangles.iter_mut().flatten().filter(|p| **p == corner) {
        p[1] += 40.0;
    }
    let mut g = Fake::default();
    g.stage_tables("HeavenlyBeachGalaxy", &[("jmp/placement/common/objinfo", vec![row("HeavenlyBeachPlanet", 2, [0.0; 3], [1.0; 3])])]);
    g.add_object("HeavenlyBeachPlanet", &[("heavenlybeachplanetwater", vec![peaked])], vec![]);
    let one = cook_stage(&mut g, &Registry::shipped().unwrap(), "HeavenlyBeachGalaxy").unwrap();
    let ribbon = one.bodies.iter().find_map(|b| b.fall.clone()).unwrap();
    assert!(ribbon.width >= 3000.0 && (ribbon.drop - 690.0).abs() < 0.1, "{ribbon:?}");
    assert_eq!(s.count(BodyKind::River), 1, "the level water over them is a river, no fall");

    // Planted fault: the level reaches called the fall, as the registry once had them. The pins refuse the table, and
    // the cook refuses the mesh.
    let wrong = Registry::parse(&registry_with("heavenlybeachplanetwater", "DxFallMat_v_x", &[(3, "fall"), (4, "Fall:reach"), (6, "-")])).unwrap();
    assert!(wrong.verify().unwrap_err().to_string().contains("DxFallMat_v_x"));
    let e = cook_stage(&mut f, &wrong, "HeavenlyBeachGalaxy").unwrap_err().to_string();
    assert!(e.contains("Fall:reach is called a fall, and 0% of its mesh falls"), "{e}");
}

// ---------------------------------------------------------------------------------------------------------------
// Beach Bowl's cold lake: IceStep hosts, the mirror deleted, the cup kept solid, the sea superseded by the bowl.

#[test]
fn the_cold_lake_hosts_icesteps_and_its_mirror_is_deleted() {
    let r = Registry::shipped().unwrap();
    let mut f = Fake::default();
    f.stage_tables(
        "HeavenlyBeachGalaxy",
        &[
            ("jmp/placement/common/stageobjinfo", vec![row("ColdTwinFallZone", 5, [7475.88, 10080.49, 41322.1], [1.0; 3])]),
            ("jmp/placement/common/objinfo", vec![row("OceanBowl", 1, [0.0; 3], [73.16, 1.0, 73.16]), row("HeavenlyBeachPlanet", 2, [0.0; 3], [1.0; 3])]),
        ],
    );
    f.stage_tables(
        "ColdTwinFallZone",
        &[
            (
                "jmp/placement/common/objinfo",
                vec![
                    row("TwinFallLakePlanet", 0, [0.0; 3], [1.0; 3]),
                    row("MorphItemNeoIce", 1, [100.0, 50.0, 0.0], [1.0; 3]),
                    row("MirrorReflectionTwinFallLake", 2, [0.0; 3], [1.0; 3]),
                    row("MirrorModelTwinFallLake", 3, [0.0; 3], [1.0; 3]),
                    row("TwinFallLakeWaterFall", 4, [0.0, 900.0, 0.0], [1.0; 3]),
                ],
            ),
            ("jmp/placement/common/areaobjinfo", vec![row("WaterCylinder", 0, [0.0, -400.0, 0.0], [3.0, 0.8, 3.0])]),
        ],
    );
    f.add_object("TwinFallLakePlanet", &[("twinfalllakeplanet", vec![square("mizu_shita_v_x", [0.0, 0.0, 0.0], 2000.0)])], floor(-300.0, 4000.0));
    f.add_object("MirrorModelTwinFallLake", &[("mirrormodeltwinfalllake", vec![square("mizunaka_renga_v", [0.0, -1.0, 0.0], 2000.0)])], vec![]);
    f.add_object(
        "HeavenlyBeachPlanet",
        &[("heavenlybeachplanetwater", vec![square("CxSeaMat", [0.0; 3], 14000.0), square("GxCupMat", [0.0, -50.0, 0.0], 14000.0), square("FxSeaMatBuckFace", [0.0; 3], 14000.0)])],
        floor(-2000.0, 16000.0),
    );
    let s = cook_stage(&mut f, &r, "HeavenlyBeachGalaxy").unwrap();
    let lake = s.bodies.iter().find(|b| b.kind == BodyKind::Pool && b.label == "lake").unwrap();
    assert!(lake.icestep, "Ice Mario's tiles lie on the lake");
    let cyl = s.bodies.iter().position(|b| b.kind == BodyKind::AreaCylinder).unwrap();
    assert!(s.bodies[cyl].icestep);
    assert_eq!(lake.physics, vec![cyl], "the lake's water is the cylinder's");
    let bowl = s.bodies.iter().find(|b| b.kind == BodyKind::Bowl).unwrap();
    assert!(!bowl.icestep, "the bowl is not in the ice item's zone");
    assert!((bowl.size[0] - 7316.0).abs() < 1e-2, "radius 100 x scale_x");
    assert!(s.suppressed.iter().any(|x| x.object == "MirrorModelTwinFallLake" && x.role == Role::Mirror));
    assert!(s.suppressed.iter().any(|x| x.object == "MirrorReflectionTwinFallLake" && x.role == Role::Mirror));
    assert!(s.suppressed.iter().any(|x| x.material == "CxSeaMat" && x.role == Role::Superseded && x.by == "Bowl"));
    assert!(!s.suppressed.iter().any(|x| x.material == "GxCupMat"), "the cup is a solid wall: kept, not suppressed");
    assert!(!s.bodies.iter().any(|b| b.model.contains("heavenlybeachplanetwater") && b.kind == BodyKind::Pool), "no pool from the cup");
    assert_eq!(s.emitters.len(), 1);
    // The lake's bed field: 300 units under the surface, 1200 quarter units, over its 2000 x 2000.
    let field = s.depth_desktop.iter().find(|d| s.bodies[d.body].label == "lake").unwrap();
    assert_eq!((field.width, field.height, field.texel), (80, 80, DEPTH_TEXEL));
    assert!(field.fine.iter().all(|&d| d == 1200), "{:?}", &field.fine[..8]);

    // Planted fault: the bowl's sea with no OceanBowl to replace it.
    let mut g = Fake::default();
    g.stage_tables("HeavenlyBeachGalaxy", &[("jmp/placement/common/objinfo", vec![row("HeavenlyBeachPlanet", 2, [0.0; 3], [1.0; 3])])]);
    g.add_object("HeavenlyBeachPlanet", &[("heavenlybeachplanetwater", vec![square("CxSeaMat", [0.0; 3], 14000.0)])], vec![]);
    let e = cook_stage(&mut g, &r, "HeavenlyBeachGalaxy").unwrap_err().to_string();
    assert!(e.contains("superseded by a Bowl body") && e.contains("places none"), "{e}");
}

#[test]
fn a_box_field_measures_its_bed_and_marks_dry_land() {
    let r = Registry::shipped().unwrap();
    let mut f = Fake::default();
    // A WaterCube of scale 2: 1000 x 1000 x 2000 high from its base at y 0. A floor at y 400 under half of it, a
    // rock at y 2500 (above the surface) under the other half.
    f.stage_tables(
        "FishTunnelGalaxy",
        &[
            ("jmp/placement/common/areaobjinfo", vec![row("WaterCube", 0, [0.0; 3], [1.0, 2.0, 1.0])]),
            ("jmp/placement/common/objinfo", vec![row("FloorPlanet", 1, [0.0; 3], [1.0; 3])]),
        ],
    );
    let h = 500.0;
    let collision = vec![
        [[-h, 400.0, -h], [0.0, 400.0, -h], [0.0, 400.0, h]],
        [[-h, 400.0, -h], [0.0, 400.0, h], [-h, 400.0, h]],
        [[0.0, 2500.0, -h], [h, 2500.0, -h], [h, 2500.0, h]],
        [[0.0, 2500.0, -h], [h, 2500.0, h], [0.0, 2500.0, h]],
    ];
    f.add_object("FloorPlanet", &[], collision);
    let s = cook_stage(&mut f, &r, "FishTunnelGalaxy").unwrap();
    assert_eq!(s.bodies.len(), 1);
    let d = &s.depth_desktop[0];
    assert_eq!((d.width, d.height), (40, 40));
    let at = |x: usize, y: usize| d.fine[y * 40 + x];
    // The box's u axis is +x: x < 20 is over the floor (depth 1600 -> 6400), x >= 20 has a rock above the surface
    // that is no bed (it is not below the surface), so no bed within reach.
    assert_eq!(at(5, 5), 6400);
    assert_eq!(at(30, 5), DEPTH_DEEP);
    assert_eq!(d.coarse[0], 6400);
    assert_eq!(d.coarse[4], DEPTH_DEEP, "a coarse texel keeps its block's deepest");
    // The stage's pak (fluid_pack.rs, NFLD v1): the box body names its field, the field its body, and the texels come
    // back whole through the file.
    let pack = fluid_pack::from_stage(&s, fluid_pack::Tier::Desktop).unwrap();
    assert_eq!(pack.bodies.len(), 1);
    assert_eq!(pack.bodies[0].kind, BodyKind::AreaBox);
    assert_eq!(pack.bodies[0].field, 0);
    assert_eq!(pack.fields[0].body, 0);
    assert_eq!(pack.fields[0].fine, d.fine);
    assert_eq!(pack.fields[0].coarse, d.coarse);
    let file = fluid_pack::write(&pack).unwrap();
    assert_eq!(&file[..4], b"NFLD");
    let data_at = fluid_pack::HEADER_BYTES + fluid_pack::BODY_BYTES + fluid_pack::FIELD_BYTES;
    assert_eq!(file.len(), data_at + (2 * d.fine.len()).div_ceil(16) * 16 + (2 * d.coarse.len()).div_ceil(16) * 16);
    assert_eq!(fluid_pack::read(&file).unwrap(), pack);
    assert_eq!(fluid_pack::write(&fluid_pack::from_stage(&s, fluid_pack::Tier::Desktop).unwrap()).unwrap(), file, "deterministic");
}

/// A scenario table: ScenarioNo, then a column for each zone with its layer bits (bit 0 LayerA: the game doubles them).
fn scenario_table(zones: &[&str], rows: &[&[i64]]) -> Rc<TableIr> {
    let mut columns = json!({ "ScenarioNo": "int" });
    for z in zones {
        columns[*z] = json!("int");
    }
    let rows: Vec<Value> = rows
        .iter()
        .enumerate()
        .map(|(i, masks)| {
            let mut o = json!({ "ScenarioNo": i + 1 });
            for (z, m) in zones.iter().zip(*masks) {
                o[*z] = json!(m);
            }
            o
        })
        .collect();
    Rc::new(TableIr::from_json(json!({ "columns": columns, "rows": rows }).to_string().as_bytes()).unwrap())
}

/// A bed is what is under the water in every scenario that has it, and stays there (RB-28). Two boxes of water, one in
/// every scenario and one in scenario 2 alone, over a floor 1600 down; nearer things that are not always there.
#[test]
fn a_bed_is_there_in_every_scenario_of_its_water() {
    let r = Registry::shipped().unwrap();
    const STAGE: &str = "FishTunnelGalaxy";
    let cook = |scenes: Option<Rc<TableIr>>, rail: i64| {
        let mut f = Fake { scenes, ..Fake::default() };
        let at = |name: &str, x: f64, y: f64| row(name, 1, [x, y, 0.0], [1.0; 3]);
        let mut lift = at("Slab", 0.0, 1800.0);
        lift["CommonPath_ID"] = json!(rail);
        f.stage_tables(
            STAGE,
            &[
                ("jmp/placement/common/areaobjinfo", vec![row("WaterCube", 0, [0.0; 3], [1.0, 2.0, 1.0])]),
                ("jmp/placement/layerb/areaobjinfo", vec![row("WaterCube", 0, [5000.0, 0.0, 0.0], [1.0, 2.0, 1.0])]),
                ("jmp/placement/common/objinfo", vec![at("Slab", 0.0, 400.0), at("Slab", 5000.0, 400.0), lift]),
                ("jmp/placement/layera/objinfo", vec![at("Slab", 5000.0, 1500.0)]),
                ("jmp/placement/layerb/objinfo", vec![at("Slab", 0.0, 1200.0), at("Slab", 5000.0, 900.0)]),
            ],
        );
        f.add_object("Slab", &[], floor(0.0, 3000.0));
        let s = cook_stage(&mut f, &r, STAGE).unwrap();
        // By where each body stands: its field's middle texel, in units.
        let mut middle: Vec<(f32, f32)> = s.depth_desktop.iter().map(|d| (d.origin[0], f32::from(d.fine[(d.height / 2 * d.width + d.width / 2) as usize]) / 4.0)).collect();
        middle.sort_by(|a, b| a.0.total_cmp(&b.0));
        middle.into_iter().map(|m| m.1).collect::<Vec<f32>>()
    };
    // Scenario 1 sets LayerA, scenario 2 LayerB.
    let scenes = || Some(scenario_table(&[STAGE], &[&[1], &[2]]));
    // The water of every scenario: the floor alone (LayerB's slab is in scenario 2 only). LayerB's water: its own layer's slab.
    assert_eq!(cook(scenes(), 3), [1600.0, 1100.0]);
    // Planted: no scenarios known (the old cook), and a slab with no rail, which stays.
    assert_eq!(cook(None, 3), [800.0, 500.0]);
    assert_eq!(cook(scenes(), -1), [200.0, 1100.0]);
    // A layer no scenario of this water has, set for another zone's name, is none of this one's.
    assert_eq!(cook(Some(scenario_table(&["OtherZone", STAGE], &[&[2, 1], &[1, 2]])), 3), [1600.0, 1100.0]);
}

// ---------------------------------------------------------------------------------------------------------------
// The disc.

#[test]
#[ignore = "cooks a disc: NEBULA_FLUID_DISC names the image or extraction"]
fn disc_census_counts_every_stage() {
    let disc = std::env::var_os("NEBULA_FLUID_DISC").expect("NEBULA_FLUID_DISC names the disc");
    let out = std::env::var_os("NEBULA_FLUID_OUT").map(std::path::PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join("nebula-fluid-census"));
    let census = cook_disc(std::path::Path::new(&disc), &out).unwrap();
    let table = census.table();
    println!("{table}");
    assert_eq!(census.stages.len(), 48, "every stage the game loads");
    assert!(census.unreached.is_empty(), "registry rows no placed object reaches: {:?}", census.unreached);
    // Every stage's paks (NFLD v1): the files cook_disc wrote read back to the stage's own pack, a second pack of the
    // stage is the same bytes, and each tier's depth texels are inside its budget.
    for s in &census.stages {
        for (tier, file) in [(fluid_pack::Tier::Desktop, "Fluid.nfld"), (fluid_pack::Tier::Mobile, "FluidMobile.nfld")] {
            let written = std::fs::read(out.join(&s.stage).join(file)).unwrap();
            let pack = fluid_pack::from_stage(s, tier).unwrap();
            assert_eq!(fluid_pack::read(&written).unwrap(), pack, "{} {file}", s.stage);
            assert_eq!(fluid_pack::write(&pack).unwrap(), written, "{} {file}: the same bytes every time", s.stage);
            assert!(pack.fields.iter().map(|f| f.bytes()).sum::<usize>() <= tier.budget(), "{} {file}", s.stage);
            assert_eq!(pack.bodies.len(), s.bodies.len());
        }
    }

    let stage = |n: &str| census.stage(n).unwrap();
    // Bigmouth (§11.3): one tunnel volume, eight OceanSpheres, three WaterCubes.
    let fish = stage("FishTunnelGalaxy");
    assert_eq!((fish.count(BodyKind::Tunnel), fish.count(BodyKind::Sphere), fish.count(BodyKind::AreaBox)), (1, 8, 3));
    assert_eq!(fish.bodies.len(), 12);
    // Snow Cap (§11.2): the globe alone, no physics owner.
    let snow = stage("SnowCapsuleGalaxy");
    assert_eq!(snow.bodies.len(), 1);
    assert_eq!(snow.bodies[0].kind, BodyKind::Globe);
    assert!(snow.bodies[0].physics.is_empty());
    assert!(snow.suppressed.iter().any(|x| x.material == "BackMat" && x.role == Role::Warp));
    // Beach Bowl's cold lake (§11.4): placed, an IceStep host, its mirror deleted.
    let beach = stage("HeavenlyBeachGalaxy");
    assert!(beach.zone_names().contains("ColdTwinFallZone"));
    assert!(beach.bodies.iter().any(|b| b.label == "lake" && b.icestep));
    assert!(beach.suppressed.iter().any(|x| x.object == "MirrorModelTwinFallLake"));
    assert_eq!(beach.count(BodyKind::Bowl), 1);
    // Good Egg (§11.4): no twin-fall lake.
    let egg = stage("EggStarGalaxy");
    assert!(!egg.zone_names().contains("TwinFallLakeZone"));
    assert!(!egg.bodies.iter().any(|b| b.model.contains("twinfalllake")));
    // The cup and the channel walls are never bodies.
    for s in &census.stages {
        for b in &s.bodies {
            assert!(!(b.model.contains("heavenlybeachplanetwater") && b.kind == BodyKind::Pool), "{}", s.stage);
        }
    }
    // Every stage's count, pinned from this census (the report lists it).
    assert_eq!(table.trim_end(), EXPECTED_CENSUS.trim_end(), "the census changed: compare {}", out.join("census.tsv").display());
}

/// The disc census (the US disc, RMGE01, SMG-rebuilt.iso), one line a stage: Census::table's form. Tab separated.
const EXPECTED_CENSUS: &str = r#"stage	bodies	Bowl	Ring	Sphere	Road	AreaBox	AreaSphere	AreaCylinder	Pool	River	Tunnel	Globe	Fall	classes	suppressed	emitters	depth_desktop	depth_mobile
AstroDome	14	0	0	0	0	0	0	0	12	0	0	0	2	Honey,Quicksand,Toxic,Water	0	0	515966	515966
AstroGalaxy	5	0	0	0	0	0	0	0	1	0	0	0	4	Water	0	0	9988	9988
BattleShipGalaxy	1	0	0	0	0	0	0	0	1	0	0	0	0	Lava	0	0	41142	41142
BeltConveyerExGalaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
BreakDownPlanetGalaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
CannonFleetGalaxy	1	0	0	1	0	0	0	0	0	0	0	0	0	Water	0	0	0	0
CocoonExGalaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
CosmosGardenGalaxy	1	0	0	0	0	0	0	0	1	0	0	0	0	Water	0	0	2500	2500
CubeBubbleExLv1Galaxy	1	0	0	0	0	0	0	0	1	0	0	0	0	Toxic	0	0	4811540	1204618
CubeBubbleExLv2Galaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
DarkRoomGalaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
EggStarGalaxy	12	0	0	7	0	0	0	0	5	0	0	0	0	Lava,Mud,Water	1	0	163462	163462
EpilogueDemoStage	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
FactoryGalaxy	1	0	0	0	0	0	0	0	1	0	0	0	0	Lava	0	0	127452	127452
FileSelect	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
FishTunnelGalaxy	12	0	0	8	0	3	0	0	0	0	1	0	0	Water	1	14	1532812	1532812
FlipPanelExGalaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
FloaterOtaKingGalaxy	2	0	0	0	0	0	0	0	2	0	0	0	0	Lava	1	0	4153848	1077462
HeavenlyBeachGalaxy	26	1	0	0	0	2	0	5	2	1	0	0	15	Water	10	11	1562506	1562506
HeavensDoorGalaxy	1	0	0	0	0	0	0	0	1	0	0	0	0	Water	0	0	10580	10580
HellProminenceGalaxy	98	0	0	0	0	0	0	0	92	3	0	3	0	Lava,Water	3	0	1769342	1769342
HoneyBeeExGalaxy	3	0	0	0	0	0	0	0	3	0	0	0	0	Honey	0	0	464530	464530
HoneyBeeKingdomGalaxy	10	0	0	0	0	0	0	0	7	1	0	0	2	Honey,Water	2	2	833374	833374
IceVolcanoGalaxy	91	0	0	0	0	51	0	0	40	0	0	0	0	Lava,Water	0	0	1275738	1275738
KoopaBattleVs1Galaxy	1	0	0	0	0	0	0	0	1	0	0	0	0	Lava	1	0	14354	14354
KoopaBattleVs2Galaxy	1	0	0	0	0	0	0	0	1	0	0	0	0	Lava	1	0	14020	14020
KoopaBattleVs3Galaxy	7	0	0	1	0	0	0	0	6	0	0	0	0	Lava,Water	4	0	114456	114456
KoopaJrShipLv1Galaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
LibraryRoom	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
OceanFloaterLandGalaxy	2	1	0	0	0	0	1	0	0	0	0	0	0	Water	3	0	524320	524320
OceanPhantomCaveGalaxy	10	0	0	0	0	3	0	4	3	0	0	0	0	Water	3	9	3649240	1949214
OceanRingGalaxy	2	0	1	0	1	0	0	0	0	0	0	0	0	Water	0	0	0	0
PeachCastleFinalGalaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
PeachCastleGardenGalaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
PhantomGalaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
ReverseKingdomGalaxy	7	0	0	0	0	0	0	0	4	1	0	0	2	Water	3	2	356516	356516
SandClockGalaxy	10	0	0	0	0	0	0	0	8	2	0	0	0	Quicksand,Water	0	0	5809366	1816478
SkullSharkGalaxy	1	0	0	1	0	0	0	0	0	0	0	0	0	Water	1	0	0	0
SnowCapsuleGalaxy	1	0	0	0	0	0	0	0	0	0	0	1	0	Water	1	0	0	0
StarDustGalaxy	3	0	0	0	0	0	0	0	0	0	0	3	0	Water	3	0	0	0
SurfingLv1Galaxy	2	0	2	0	0	0	0	0	0	0	0	0	0	Water	0	0	0	0
SurfingLv2Galaxy	1	0	1	0	0	0	0	0	0	0	0	0	0	Water	0	0	0	0
TamakoroExLv1Galaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
TamakoroExLv2Galaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
TearDropGalaxy	1	0	0	1	0	0	0	0	0	0	0	0	0	Water	0	0	0	0
TeresaMario2DGalaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
TransformationExGalaxy	1	0	0	0	0	0	0	0	0	1	0	0	0	Water	0	0	92032	92032
TriLegLv1Galaxy	0	0	0	0	0	0	0	0	0	0	0	0	0	-	0	0	0	0
"#;
