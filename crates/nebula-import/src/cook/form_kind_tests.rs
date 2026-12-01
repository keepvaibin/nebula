//! FORM's kind (R3.2b, FRAME-MODEL 2.9). Each form's kind is checked against the pass and blend rule restated from
//! the file's other fields: blended exactly when its material is translucent (MATL's flag), alpha-tested exactly when
//! the form tests alpha (FORM's flags) and is not blended, opaque otherwise; no other value. Here on cooked glTF
//! models, and over every form of every model of the three discs' stores (`every_form_of_the_discs_has_its_kind`).
use super::*;

const MATL_FLAGS: usize = 20;
const FORM_MATERIAL: usize = 16;
const FORM_FLAGS: usize = 53;
const FORM_KIND: usize = 56;
const MATL_TRANSLUCENT: u32 = 1 << 0;
const FORM_ALPHA_TEST: u8 = 1 << 2;

fn le(bytes: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(bytes[at..at + 4].try_into().unwrap())
}

/// A cooked model's forms: where each kind is, and what the rule gives it.
struct Kinds {
    /// (the kind's byte in the block, the kind written, the rule's kind)
    forms: Vec<(usize, u8, u8)>,
}

impl Kinds {
    fn of(bytes: &[u8]) -> Result<Kinds> {
        let table = sections(bytes)?;
        let (matl, form) = (section(&table, b"MATL")?, section(&table, b"FORM")?);
        if (form.stride as usize) < FORM_BYTES {
            bail!("FORM's entries are {} bytes: written before the kind ({FORM_BYTES})", form.stride);
        }
        let mut forms = Vec::with_capacity(form.count as usize);
        for i in 0..form.count as usize {
            let e = form.at as usize + i * form.stride as usize;
            let material = le(bytes, e + FORM_MATERIAL);
            if material >= matl.count {
                bail!("form {i} names material {material} of {}", matl.count);
            }
            let translucent = le(bytes, matl.at as usize + material as usize * matl.stride as usize + MATL_FLAGS) & MATL_TRANSLUCENT != 0;
            let tested = bytes[e + FORM_FLAGS] & FORM_ALPHA_TEST != 0;
            let rule = if translucent {
                FORM_KIND_BLENDED
            } else if tested {
                FORM_KIND_ALPHA_TESTED
            } else {
                FORM_KIND_OPAQUE
            };
            forms.push((e + FORM_KIND, bytes[e + FORM_KIND], rule));
        }
        Ok(Kinds { forms })
    }

    /// Each form whose kind is not the rule's, as a line.
    fn faults(&self) -> Vec<String> {
        self.forms
            .iter()
            .enumerate()
            .filter(|(_, &(_, kind, rule))| kind != rule)
            .map(|(i, &(_, kind, rule))| format!("form {i}: kind {kind}, the rule gives {rule}"))
            .collect()
    }
}

/// A triangle drawn once with each material of `materials` (a glTF material's JSON each).
fn triangles(materials: &[&str]) -> Vec<u8> {
    let mut data = Vec::new();
    for v in [0.0f32, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0] {
        data.extend_from_slice(&v.to_le_bytes());
    }
    for v in [0u16, 1, 2] {
        data.extend_from_slice(&v.to_le_bytes());
    }
    let encoded = super::super::gltf::base64_text(&data);
    let drawn: Vec<String> = (0..materials.len()).map(|m| format!(r#"{{"attributes":{{"POSITION":0}},"indices":1,"material":{m}}}"#)).collect();
    format!(
        r#"{{"asset":{{"version":"2.0"}},"scene":0,"scenes":[{{"nodes":[0]}}],"nodes":[{{"mesh":0}}],
            "materials":[{}],
            "meshes":[{{"primitives":[{}]}}],
            "accessors":[{{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}},{{"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}}],
            "bufferViews":[{{"buffer":0,"byteLength":36}},{{"buffer":0,"byteOffset":36,"byteLength":6}}],
            "buffers":[{{"byteLength":42,"uri":"data:application/octet-stream;base64,{encoded}"}}]}}"#,
        materials.join(","),
        drawn.join(",")
    )
    .into_bytes()
}

#[test]
fn a_forms_kind_is_its_blend_then_its_alpha_test() {
    assert_eq!(form_kind(false, false), FORM_KIND_OPAQUE);
    assert_eq!(form_kind(false, true), FORM_KIND_ALPHA_TESTED);
    assert_eq!(form_kind(true, false), FORM_KIND_BLENDED);
    assert_eq!(form_kind(true, true), FORM_KIND_BLENDED, "a translucent form that tests alpha is blended");
}

#[test]
fn a_cooked_models_kinds_follow_the_rule_and_a_planted_wrong_kind_is_refused() {
    let gltf = triangles(&[
        r#"{"name":"opaque"}"#,
        r#"{"name":"tested","alphaMode":"MASK","alphaCutoff":0.5}"#,
        r#"{"name":"blended","alphaMode":"BLEND"}"#,
        r#"{"name":"unlit","alphaMode":"MASK","extensions":{"KHR_materials_unlit":{}}}"#,
    ]);
    // The test takes what the cook notes (refuse::reading).
    let _reading = super::super::refuse::reading();
    let (bytes, _) = super::super::gltf::to_files(&gltf, None, "kinds").unwrap();
    let table = sections(&bytes).unwrap();
    assert_eq!(section(&table, b"FORM").unwrap().stride as usize, FORM_BYTES);
    let names = names(&bytes).unwrap().materials;
    let kinds = Kinds::of(&bytes).unwrap();
    assert_eq!(kinds.faults(), Vec::<String>::new());
    // Every material's forms by name: each of the three kinds is written, and the padding after the kind is zero.
    let form = section(&table, b"FORM").unwrap();
    let mut seen = [0usize; 3];
    for (i, &(at, kind, _)) in kinds.forms.iter().enumerate() {
        let material = le(&bytes, form.at as usize + i * form.stride as usize + FORM_MATERIAL) as usize;
        let wanted = match names[material].as_str() {
            "opaque" => FORM_KIND_OPAQUE,
            "tested" | "unlit" => FORM_KIND_ALPHA_TESTED,
            "blended" => FORM_KIND_BLENDED,
            other => panic!("a material the document does not have: {other}"),
        };
        assert_eq!(kind, wanted, "form {i} of {}", names[material]);
        // R3.9's description after the kind: a masked form's test is "alpha at least its cutoff" (the document's 0.5,
        // as the material's reference 127), an unmasked form's none. The document's materials have no map and no
        // coordinate.
        let (mode, cutoff) = (bytes[at + 1], f32::from_le_bytes(bytes[at + 4..at + 8].try_into().unwrap()));
        let masked = kind == FORM_KIND_ALPHA_TESTED;
        assert_eq!((mode, cutoff), if masked { (programs::ALPHA_GEQUAL, 127.0 / 255.0) } else { (programs::ALPHA_NONE, 0.0) });
        assert_eq!((bytes[at + 2], bytes[at + 3]), (0xFF, 0xFF));
        assert_eq!(&bytes[at + 8..at + 24], &[0u8; 16]);
        seen[kind as usize] += 1;
    }
    assert!(seen.iter().all(|&n| n > 0), "{seen:?}");
    // A planted wrong kind, each way, and a kind no reader knows: the check names the form.
    for (i, &(at, kind, _)) in kinds.forms.iter().enumerate() {
        for planted in [FORM_KIND_OPAQUE, FORM_KIND_ALPHA_TESTED, FORM_KIND_BLENDED, 3, 0xFF] {
            if planted == kind {
                continue;
            }
            let mut wrong = bytes.clone();
            wrong[at] = planted;
            assert_eq!(Kinds::of(&wrong).unwrap().faults(), vec![format!("form {i}: kind {planted}, the rule gives {kind}")]);
        }
    }
    // A FORM written before the kind (store 52's 56 bytes) is refused, not read as opaque.
    let mut short = bytes.clone();
    let entry = table.iter().position(|s| &s.name == b"FORM").unwrap();
    let at = le(&bytes, 20) as usize + entry * SECTION_BYTES + 20;
    short[at..at + 4].copy_from_slice(&56u32.to_le_bytes());
    assert!(Kinds::of(&short).err().unwrap().to_string().contains("written before the kind"));
}

/// Every form of every model of each store in NEBULA_GAME_PAKS (the three discs' game.pak, cooked by this tree's
/// importer, separated by ';'): its kind is the rule's. Each store holds models and forms of all three kinds, and a
/// planted wrong kind in its first model is refused.
#[test]
#[ignore]
fn every_form_of_the_discs_has_its_kind() {
    let paks = std::env::var("NEBULA_GAME_PAKS").expect("NEBULA_GAME_PAKS: the stores, separated by ';'");
    for pak in paks.split(';') {
        let (mut models, mut counts, mut faults, mut planted) = (0usize, [0usize; 3], Vec::new(), false);
        super::super::store::visit_folder(std::path::Path::new(pak), "", &mut |path, bytes| {
            if bytes.len() < 8 || le(&bytes, 0) != MAGIC {
                return;
            }
            let kinds = match Kinds::of(&bytes) {
                Ok(kinds) => kinds,
                Err(error) => return faults.push(format!("{path}: {error:#}")),
            };
            models += 1;
            for &(_, kind, _) in &kinds.forms {
                if let Some(n) = counts.get_mut(kind as usize) {
                    *n += 1;
                }
            }
            faults.extend(kinds.faults().into_iter().map(|f| format!("{path}: {f}")));
            if !planted {
                if let Some(&(at, kind, _)) = kinds.forms.first() {
                    let mut wrong = bytes.clone();
                    wrong[at] = if kind == FORM_KIND_BLENDED { FORM_KIND_OPAQUE } else { FORM_KIND_BLENDED };
                    assert_eq!(Kinds::of(&wrong).unwrap().faults().len(), 1, "{path}: a planted wrong kind is refused");
                    planted = true;
                }
            }
        })
        .unwrap();
        println!("{pak}: {models} models; forms opaque {}, alpha-tested {}, blended {}; {} faults", counts[0], counts[1], counts[2], faults.len());
        assert!(faults.is_empty(), "{pak}: {} faults, the first: {:#?}", faults.len(), &faults[..faults.len().min(20)]);
        assert!(planted && models > 100 && counts.iter().all(|&n| n > 0), "{pak}: {models} models, {counts:?}");
    }
}
