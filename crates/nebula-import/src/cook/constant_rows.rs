//! A form's constant rows as the cook writes them (FRAME-MODEL 2.11): `CBLK`, each row of a form in final floats, and
//! `CROW`, where each row takes its value. The game computes a source's rows from its own sources
//! (`Material::fillSource`, native/petari/src/Game/Render/Material.cpp) and checks `CBLK` against them at load with
//! `--diagnostics material-rows` (native/petari/src/Game/Render/ModelData.cpp). Every row names its source, since game
//! code and mods write any register of any material; a row the material does not have (stage colours it was not cooked
//! with, fog it does not have) names none, and `CBLK` holds its value. The cook gives as floats what the cooked material
//! holds; the ambient pair (global, set at run time) and a coordinate's matrix rows (made by the matrix's calc, turned by
//! the picture's view on a billboard) it only names, with zeros in `CBLK`.
//!
//! The row numbers below are the cook's own: the programs name the rows they read by them (programs.rs), and they end
//! here. The model file holds no row number.
use super::model_ir::{MaterialIr, TextureIr};

/// The cook's row numbers (programs.rs).
pub const ROW_CONSTANT: u32 = 3;
pub const ROW_MATERIAL_COLOR: u32 = 7;
pub const ROW_AMBIENT_COLOR: u32 = 9;
pub const ROW_FOG: u32 = 11;
pub const ROW_FOG_COLOR: u32 = 12;
pub const ROW_ALPHA_REF: u32 = 13;
pub const ROW_OVERRIDE: u32 = 14;
pub const ROW_SCALE: u32 = 1 << 16;
pub const ROW_WARP: u32 = 2 << 16;
pub const ROW_COORD: u32 = 3 << 16;

/// NEBULA_SOURCE_* and the flags of NebulaModelRowSource.
pub const SOURCE_NONE: u8 = 0;
pub const SOURCE_REGISTER: u8 = 1;
pub const SOURCE_CONSTANT: u8 = 2;
pub const SOURCE_MATERIAL_COLOR: u8 = 3;
pub const SOURCE_AMBIENT: u8 = 4;
pub const SOURCE_FOG: u8 = 5;
pub const SOURCE_FOG_COLOR: u8 = 6;
pub const SOURCE_PASS: u8 = 7;
pub const SOURCE_MAP_SIZE: u8 = 8;
pub const SOURCE_WARP: u8 = 9;
pub const SOURCE_COORD: u8 = 10;
pub const AT_LOAD: u8 = 1 << 0;
pub const EYE_ON_BILLBOARD: u8 = 1 << 1;

/// NEBULA_FORM_PASS_PLAYER_OPACITY: its form's alpha reference is 0.
const PASS_PLAYER_OPACITY: u8 = 16;
/// NEBULA_COORD_IDENTITY, NEBULA_NONE32, NEBULA_SLOT_NO_MAP.
const COORD_IDENTITY: u32 = u32::MAX;
const NO_TEXTURE: u32 = u32::MAX;
const NO_MAP: u16 = 0xFFFF;

/// One CROW entry: 8 bytes, NebulaModelRowSource.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct RowSource {
    pub source: u8,
    pub flags: u8,
    /// How it is written: 1 a copy, 3 a row of a coordinate's matrix, 2 a row of a warp matrix.
    pub rows: u8,
    /// The matrix's row, 0 for a copy.
    pub part: u8,
    pub index: u32,
}

impl RowSource {
    fn copy(source: u8, index: u32, at_load: bool) -> RowSource {
        RowSource { source, flags: if at_load { AT_LOAD } else { 0 }, rows: 1, part: 0, index }
    }

    pub fn bytes(&self) -> [u8; 8] {
        let i = self.index.to_le_bytes();
        [self.source, self.flags, self.rows, self.part, i[0], i[1], i[2], i[3]]
    }
}

fn color(c: [u8; 4]) -> [f32; 4] {
    c.map(|v| f32::from(v) / 255.0)
}

/// CoordMatrix::readsEye for a cooked matrix's info byte: a mode with a matrix that does not follow the view.
fn reads_eye(info: u8) -> bool {
    let mode = info & 0x3F;
    mode != 0 && !matches!(mode, 2 | 5 | 8 | 10 | 11)
}

/// The row `row` of a form of material `m` drawn under the replacing pass bits `pass` (`fog_linear`: the form's fog is
/// the draw's, over a material cooked without any): its value in `CBLK` and its `CROW` entry. `slots` are the material's slots as SLOT holds them (material_slots), `textures` the model's.
pub fn row(m: &MaterialIr, slots: &[(u32, u16, u8)], textures: &[TextureIr], pass: u8, fog_linear: bool, row: u32) -> ([f32; 4], RowSource) {
    if row >= ROW_COORD {
        let at = row - ROW_COORD;
        let (coord, r) = (at / 3, at % 3);
        let place = m.coords.get(coord as usize).map_or(COORD_IDENTITY, |c| c.matrix);
        let source = RowSource { source: SOURCE_COORD, flags: 0, rows: 3, part: r as u8, index: coord };
        // Material::init makes a matrix for each cooked coordinate matrix's slot; the last one of a slot gives its mode.
        let matrix = if place == COORD_IDENTITY { None } else { m.matrices.iter().rev().find(|t| u32::from(t.slot) == place) };
        return match matrix {
            Some(t) => {
                let eye = m.on_billboard && reads_eye(t.info);
                ([0.0; 4], RowSource { flags: if eye { EYE_ON_BILLBOARD } else { 0 }, ..source })
            }
            None => {
                let mut v = [0.0f32; 4];
                v[r as usize] = 1.0;
                (v, RowSource { flags: AT_LOAD, ..source })
            }
        };
    }
    if row >= ROW_WARP {
        let at = row - ROW_WARP;
        let (warp, r) = (at / 2, at % 2);
        if !m.has_indirect {
            let mut v = [0.0f32; 4];
            v[r as usize] = 1.0;
            return (v, RowSource::copy(SOURCE_NONE, 0, true));
        }
        return match m.warps.get(warp as usize) {
            Some(w) => {
                let c = w.rows[r as usize];
                ([c[0], c[1], c[2], 0.0], RowSource { source: SOURCE_WARP, flags: AT_LOAD, rows: 2, part: r as u8, index: warp })
            }
            None => ([0.0; 4], RowSource::copy(SOURCE_NONE, 0, true)),
        };
    }
    if row >= ROW_SCALE {
        let coord = row - ROW_SCALE;
        // The size of map n's texture: 1 by 1 without one; one the model does not hold (a material table's, whose
        // textures are another model's) is known only at run time.
        let size_of = |map: u32| -> Option<[f32; 2]> {
            let number = slots.get(map as usize).map_or(NO_TEXTURE, |s| s.0);
            if number == NO_TEXTURE {
                return Some([1.0, 1.0]);
            }
            textures.get(number as usize).map(|t| [t.width as f32, t.height as f32])
        };
        let own = size_of(coord);
        let map = slots.get(coord as usize).map_or(NO_MAP, |s| s.1);
        let scale = if map != NO_MAP { size_of(u32::from(map)) } else { own };
        return match (scale, own) {
            (Some(s), Some(o)) => ([s[0], s[1], o[0], o[1]], RowSource::copy(SOURCE_MAP_SIZE, coord, true)),
            _ => ([0.0; 4], RowSource::copy(SOURCE_MAP_SIZE, coord, false)),
        };
    }
    match row {
        ROW_OVERRIDE => ([0.0; 4], RowSource::copy(SOURCE_PASS, 0, true)),
        ROW_ALPHA_REF => {
            let v = if pass & PASS_PLAYER_OPACITY != 0 {
                [0.0; 4]
            } else {
                [f32::from(m.alpha_ref0) / 255.0, f32::from(m.alpha_ref1) / 255.0, 0.0, 0.0]
            };
            (v, RowSource::copy(SOURCE_NONE, 0, true))
        }
        ROW_FOG_COLOR => {
            let c = m.fog.color;
            if !m.has_fog {
                return ([0.0; 4], RowSource::copy(if fog_linear { SOURCE_FOG_COLOR } else { SOURCE_NONE }, 0, true));
            }
            let v = [f32::from(c[0]) / 255.0, f32::from(c[1]) / 255.0, f32::from(c[2]) / 255.0, f32::from(m.fog.kind)];
            (v, RowSource::copy(SOURCE_FOG_COLOR, 0, true))
        }
        ROW_FOG => {
            let f = &m.fog;
            if !m.has_fog {
                return ([0.0; 4], RowSource::copy(if fog_linear { SOURCE_FOG } else { SOURCE_NONE }, 0, true));
            }
            ([f.start, f.end, f.near, f.far], RowSource::copy(SOURCE_FOG, 0, true))
        }
        r if r >= ROW_AMBIENT_COLOR => ([0.0; 4], RowSource::copy(SOURCE_AMBIENT, (r - ROW_AMBIENT_COLOR) & 1, false)),
        r if r >= ROW_MATERIAL_COLOR => {
            let n = r - ROW_MATERIAL_COLOR;
            (color(m.material_color[n as usize]), RowSource::copy(SOURCE_MATERIAL_COLOR, n, true))
        }
        r if r >= ROW_CONSTANT => {
            let n = r - ROW_CONSTANT;
            if !m.has_stage_colors {
                return ([1.0; 4], RowSource::copy(SOURCE_NONE, 0, true));
            }
            (color(m.constants[n as usize]), RowSource::copy(SOURCE_CONSTANT, n, true))
        }
        r => {
            if !m.has_stage_colors {
                return ([1.0; 4], RowSource::copy(SOURCE_NONE, 0, true));
            }
            (m.registers[r as usize].map(|c| f32::from(c) / 255.0), RowSource::copy(SOURCE_REGISTER, r, true))
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::cook::model_ir::{CoordIr, CoordMatrixIr, FogIr, WarpIr};

    fn material() -> MaterialIr {
        MaterialIr {
            has_stage_colors: true,
            registers: [[255, -255, 510, 1023], [0; 4], [0; 4], [0; 4]],
            constants: [[0, 51, 102, 255], [0; 4], [0; 4], [255; 4]],
            material_color: [[255, 0, 0, 255], [1, 2, 3, 4]],
            alpha_ref0: 128,
            alpha_ref1: 255,
            has_fog: true,
            fog: FogIr { kind: 2, start: 10.0, end: 20.0, near: 1.0, far: 1000.0, color: [255, 128, 0, 9] },
            ..MaterialIr::default()
        }
    }

    fn texture(width: u32, height: u32) -> TextureIr {
        TextureIr {
            name: String::new(),
            format: 0,
            width,
            height,
            wrap_s: 0,
            wrap_t: 0,
            mipmap: 0,
            anisotropy: 0,
            min_filter: 0,
            mag_filter: 0,
            min_lod: 0.0,
            max_lod: 0.0,
            levels: 1,
            lod_bias: 0.0,
            record: 0,
        }
    }

    #[test]
    fn colours_are_divided_once_and_name_their_register() {
        let m = material();
        let (v, s) = row(&m, &[], &[], 0, false, 0);
        assert_eq!(v, [1.0, -1.0, 2.0, 1023.0 / 255.0]);
        assert_eq!(s, RowSource { source: SOURCE_REGISTER, flags: AT_LOAD, rows: 1, part: 0, index: 0 });
        assert_eq!(row(&m, &[], &[], 0, false, ROW_CONSTANT).0, [0.0, 0.2, 0.4, 1.0]);
        assert_eq!(row(&m, &[], &[], 0, false, ROW_CONSTANT + 3).1.index, 3);
        assert_eq!(row(&m, &[], &[], 0, false, ROW_MATERIAL_COLOR + 1).0, [1.0 / 255.0, 2.0 / 255.0, 3.0 / 255.0, 4.0 / 255.0]);
        // No stage colours: the registers and constants read all ones and name no source.
        let plain = MaterialIr { has_stage_colors: false, ..material() };
        assert_eq!(row(&plain, &[], &[], 0, false, 2), ([1.0; 4], RowSource::copy(SOURCE_NONE, 0, true)));
        assert_eq!(row(&plain, &[], &[], 0, false, ROW_CONSTANT + 1), ([1.0; 4], RowSource::copy(SOURCE_NONE, 0, true)));
    }

    #[test]
    fn the_ambient_pair_is_named_only() {
        assert_eq!(row(&material(), &[], &[], 0, false, ROW_AMBIENT_COLOR + 1), ([0.0; 4], RowSource::copy(SOURCE_AMBIENT, 1, false)));
    }

    #[test]
    fn fog_alpha_and_the_pass() {
        let m = material();
        assert_eq!(row(&m, &[], &[], 0, false, ROW_FOG).0, [10.0, 20.0, 1.0, 1000.0]);
        assert_eq!(row(&m, &[], &[], 0, false, ROW_FOG_COLOR).0, [1.0, 128.0 / 255.0, 0.0, 2.0]);
        let unfogged = MaterialIr { has_fog: false, ..material() };
        // No fog: zeros and no source, but for the form whose fog is the draw's.
        assert_eq!(row(&unfogged, &[], &[], 0, false, ROW_FOG), ([0.0; 4], RowSource::copy(SOURCE_NONE, 0, true)));
        assert_eq!(row(&unfogged, &[], &[], 0, false, ROW_FOG_COLOR), ([0.0; 4], RowSource::copy(SOURCE_NONE, 0, true)));
        assert_eq!(row(&unfogged, &[], &[], 0, true, ROW_FOG), ([0.0; 4], RowSource::copy(SOURCE_FOG, 0, true)));
        assert_eq!(row(&unfogged, &[], &[], 0, true, ROW_FOG_COLOR), ([0.0; 4], RowSource::copy(SOURCE_FOG_COLOR, 0, true)));
        assert_eq!(row(&m, &[], &[], 0, false, ROW_ALPHA_REF).0, [128.0 / 255.0, 1.0, 0.0, 0.0]);
        // The player's opacity pass: the alpha reference 0 (MaterialDraw::applyPass).
        assert_eq!(row(&m, &[], &[], 16 | 32, false, ROW_ALPHA_REF), ([0.0; 4], RowSource::copy(SOURCE_NONE, 0, true)));
        assert_eq!(row(&m, &[], &[], 1, false, ROW_ALPHA_REF).0[1], 1.0);
        assert_eq!(row(&m, &[], &[], 0, false, ROW_OVERRIDE), ([0.0; 4], RowSource::copy(SOURCE_PASS, 0, true)));
    }

    #[test]
    fn warp_rows() {
        let none = material();
        assert_eq!(row(&none, &[], &[], 0, false, ROW_WARP + 1), ([0.0, 1.0, 0.0, 0.0], RowSource::copy(SOURCE_NONE, 0, true)));
        let m = MaterialIr { has_indirect: true, warps: vec![WarpIr { rows: [[0.5, 0.0, 0.25], [0.0, 0.5, -0.25]] }], ..material() };
        assert_eq!(row(&m, &[], &[], 0, false, ROW_WARP + 1),
                   ([0.0, 0.5, -0.25, 0.0], RowSource { source: SOURCE_WARP, flags: AT_LOAD, rows: 2, part: 1, index: 0 }));
        // Past the warp count: zeros, written by nothing.
        assert_eq!(row(&m, &[], &[], 0, false, ROW_WARP + 2), ([0.0; 4], RowSource::copy(SOURCE_NONE, 0, true)));
    }

    #[test]
    fn scale_rows_from_the_cooked_texture_sizes() {
        let textures = [texture(64, 32), texture(128, 256)];
        let slots = [(0u32, 1u16, 3u8), (1, NO_MAP, 1), (NO_TEXTURE, NO_MAP, 0), (5, NO_MAP, 1)];
        let m = material();
        // Map 0's size and its scale map's (map 1).
        assert_eq!(row(&m, &slots, &textures, 0, false, ROW_SCALE), ([128.0, 256.0, 64.0, 32.0], RowSource::copy(SOURCE_MAP_SIZE, 0, true)));
        // No scale map: the map's own size twice.
        assert_eq!(row(&m, &slots, &textures, 0, false, ROW_SCALE + 1).0, [128.0, 256.0, 128.0, 256.0]);
        // No texture, or a coordinate past the slots: 1 by 1.
        assert_eq!(row(&m, &slots, &textures, 0, false, ROW_SCALE + 2).0, [1.0; 4]);
        assert_eq!(row(&m, &slots, &textures, 0, false, ROW_SCALE + 9).0, [1.0; 4]);
        // A texture the model does not hold: named only.
        assert_eq!(row(&m, &slots, &textures, 0, false, ROW_SCALE + 3), ([0.0; 4], RowSource::copy(SOURCE_MAP_SIZE, 3, false)));
    }

    #[test]
    fn coordinate_rows() {
        let matrix = |slot: u8, info: u8| CoordMatrixIr {
            slot,
            projection: 0,
            info,
            center: [0.0; 3],
            scale: [1.0; 2],
            rotation: 0.0,
            translation: [0.0; 2],
            effect: [[0.0; 4]; 4],
        };
        let m = MaterialIr {
            coords: vec![CoordIr { kind: 1, source: 4, matrix: COORD_IDENTITY }, CoordIr { kind: 1, source: 0, matrix: 1 }],
            matrices: vec![matrix(1, 1)],
            ..material()
        };
        // Through the identity: its rows at load.
        assert_eq!(row(&m, &[], &[], 0, false, ROW_COORD + 2),
                   ([0.0, 0.0, 1.0, 0.0], RowSource { source: SOURCE_COORD, flags: AT_LOAD, rows: 3, part: 2, index: 0 }));
        // Through a matrix: named, its rows the game's.
        assert_eq!(row(&m, &[], &[], 0, false, ROW_COORD + 4),
                   ([0.0; 4], RowSource { source: SOURCE_COORD, flags: 0, rows: 3, part: 1, index: 1 }));
        // Past the coordinates: the identity.
        assert_eq!(row(&m, &[], &[], 0, false, ROW_COORD + 6).0, [1.0, 0.0, 0.0, 0.0]);
        // On a billboard a matrix that reads the eye is marked; one that follows the view (mode 8, a projection map) is not.
        let board = MaterialIr { on_billboard: true, ..m.clone() };
        assert_eq!(row(&board, &[], &[], 0, false, ROW_COORD + 3).1.flags, EYE_ON_BILLBOARD);
        let follows = MaterialIr { matrices: vec![matrix(1, 8 | 0x80)], ..board };
        assert_eq!(row(&follows, &[], &[], 0, false, ROW_COORD + 3).1.flags, 0);
    }

    #[test]
    fn an_entry_is_eight_bytes_in_the_reader_order() {
        let s = RowSource { source: SOURCE_WARP, flags: AT_LOAD, rows: 2, part: 1, index: 0x0102_0304 };
        assert_eq!(s.bytes(), [9, 1, 2, 1, 4, 3, 2, 1]);
    }
}
