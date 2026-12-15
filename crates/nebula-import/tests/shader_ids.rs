//! The importer's shader ids and particle row against the game's headers (native/include/nebula_game_api.h NebulaShaderId,
//! nebula_frame_list.h NebulaParticleShape): the cook's pipeline list names both, and a list that names another form than the
//! game asks leaves an effect's first draws out until the right pipeline is made.

use nebula_import::cook::pipeline_list::{PARTICLE_SHAPE_BYTES, SHADER_PARTICLE, SHADER_PARTICLE_SHAPES};

fn game_id(name: &str) -> Option<u64> {
    let header = include_str!("../../../native/include/nebula_game_api.h");
    header.lines().find_map(|line| {
        let (left, right) = line.trim().split_once('=')?;
        if left.trim() != name {
            return None;
        }
        right.split(',').next()?.trim().parse().ok()
    })
}

#[test]
fn particle_shader_ids_are_the_games() {
    assert_eq!(game_id("NEBULA_SHADER_PARTICLE"), Some(SHADER_PARTICLE));
    assert_eq!(game_id("NEBULA_SHADER_RETIRED_42"), Some(42));
    assert_eq!(game_id("NEBULA_SHADER_PARTICLE_SHAPES"), Some(SHADER_PARTICLE_SHAPES));
}

/// The bytes of a C struct of floats and uint32_ts, each alone or an array.
fn struct_bytes(header: &str, name: &str) -> Option<u32> {
    let body = header.split_once(&format!("typedef struct {name} {{"))?.1.split_once(&format!("}} {name};"))?.0;
    let mut bytes = 0;
    let mut rest = body;
    let mut code = String::new();
    while let Some((before, after)) = rest.split_once("/*") {
        code += before;
        rest = after.split_once("*/")?.1;
    }
    code += rest;
    for field in code.split(';').map(str::trim).filter(|f| !f.is_empty()) {
        let field = field.strip_prefix("float ").or_else(|| field.strip_prefix("uint32_t "))?;
        bytes += 4 * match field.split_once('[') {
            Some((_, count)) => count.trim_end_matches(']').parse::<u32>().ok()?,
            None => 1,
        };
    }
    Some(bytes)
}

#[test]
fn a_particle_row_is_the_games() {
    let header = include_str!("../../../native/include/nebula_frame_list.h");
    assert_eq!(struct_bytes(header, "NebulaParticleShape"), Some(PARTICLE_SHAPE_BYTES));
}
