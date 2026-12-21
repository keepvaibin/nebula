// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! The cook's fluid numbers against the water shaders' (runtime/shaders/water): the sea's medium a pass takes where
//! the stage's pak gives none (water_optics.hlsli kSeaSigmaA, kSeaSigmaS, kScatterG), water's index and gravity
//! (water_common.hlsli kWaterIor, kWaterGravity) and the falls' aeration length (kFallAerationLength) are the cook's
//! (fluid_bodies.rs MEDIA "sea", FALL_GRAVITY; fluid_pack.rs FALL_AERATION_LENGTH). A planted change to either side
//! fails here.

use nebula_import::cook::fluid_bodies::{medium, FALL_GRAVITY};
use nebula_import::cook::fluid_pack::FALL_AERATION_LENGTH;
use std::path::PathBuf;

fn shader(relative: &str) -> String {
    let path = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../runtime/shaders").join(relative);
    let text = std::fs::read_to_string(&path).unwrap_or_else(|e| panic!("{}: {e}", path.display()));
    strip_comments(&text)
}

/// The source without its line comments (the shaders' only comments).
fn strip_comments(text: &str) -> String {
    text.lines().map(|l| l.split("//").next().unwrap_or("")).collect::<Vec<_>>().join("\n")
}

/// A shader constant's value: `static const float NAME = v;` or `static const float3 NAME = float3(a, b, c)`, with
/// an optional `/ d` after it.
fn constant(src: &str, name: &str) -> [f32; 3] {
    let head = ["static const float3 ", "static const float "]
        .iter()
        .find_map(|t| src.find(&format!("{t}{name} =")).map(|at| at + t.len() + name.len() + 2))
        .unwrap_or_else(|| panic!("no shader constant {name}"));
    let rest = src[head..].trim_start();
    let end = rest.find(';').unwrap_or_else(|| panic!("{name}: no ;"));
    let expr = &rest[..end];
    let number = |s: &str| -> f32 {
        let s = s.trim().trim_end_matches('f');
        s.parse().unwrap_or_else(|_| panic!("{name}: {s:?} is not a number"))
    };
    let (body, divisor) = match expr.rsplit_once('/') {
        Some((b, d)) => (b.trim(), number(d)),
        None => (expr.trim(), 1.0),
    };
    let values: Vec<f32> = match body.strip_prefix("float3(").and_then(|b| b.strip_suffix(')')) {
        Some(inner) => inner.split(',').map(number).collect(),
        None => vec![number(body); 3],
    };
    assert_eq!(values.len(), 3, "{name}: {expr}");
    [values[0] / divisor, values[1] / divisor, values[2] / divisor]
}

fn close(a: [f32; 3], b: [f32; 3]) -> bool {
    a.iter().zip(b.iter()).all(|(x, y)| (x - y).abs() <= 1e-7 * y.abs().max(1e-3))
}

#[test]
fn sea_medium_is_the_cooks() {
    let optics = shader("water/water_optics.hlsli");
    let sea = medium("sea").expect("MEDIA has the sea");
    let per_unit = |v: [f32; 3]| v.map(|x| x / 100.0);
    assert!(close(constant(&optics, "kSeaSigmaA"), per_unit(sea.sigma_a)), "kSeaSigmaA is MEDIA sea's sigma_a per unit");
    assert!(close(constant(&optics, "kSeaSigmaS"), per_unit(sea.sigma_s)), "kSeaSigmaS is MEDIA sea's sigma_s per unit");
    assert!(close(constant(&optics, "kScatterG"), [sea.g; 3]), "kScatterG is MEDIA sea's g");
}

#[test]
fn water_index_and_gravity_are_the_cooks() {
    let common = shader("water/water_common.hlsli");
    let sea = medium("sea").expect("MEDIA has the sea");
    assert!(close(constant(&common, "kWaterIor"), [sea.ior; 3]), "kWaterIor is MEDIA sea's index");
    assert!(close(constant(&common, "kWaterGravity"), [FALL_GRAVITY; 3]), "kWaterGravity is FALL_GRAVITY");
}

#[test]
fn fall_aeration_is_the_cooks() {
    let optics = shader("water/water_optics.hlsli");
    assert!(close(constant(&optics, "kFallAerationLength"), [FALL_AERATION_LENGTH; 3]), "kFallAerationLength is FALL_AERATION_LENGTH");
}

#[test]
fn constant_reader_refuses_a_changed_value() {
    // The reader itself: a constant edited by one digit no longer compares equal (the guard can fail).
    let src = "static const float3 kSeaSigmaA = float3(0.2224f, 0.0565f, 0.0092f) / 100.0f;\n";
    let sea = medium("sea").expect("MEDIA has the sea");
    assert!(close(constant(src, "kSeaSigmaA"), sea.sigma_a.map(|x| x / 100.0)));
    let planted = src.replace("0.0565f", "0.0566f");
    assert!(!close(constant(&planted, "kSeaSigmaA"), sea.sigma_a.map(|x| x / 100.0)));
}
