#pragma once

// The row numbers a layout material names its constant rows by (Game/Ui/Material.cpp: a layout's forms list their rows by
// them, from the importer's layout data). A model file holds none: its rows are CBLK and CROW (FRAME-MODEL 2.11). A row is
// a kind and an index, kind << 16 | index: kind 0 the fixed rows, then a coordinate's scale, a warp matrix's rows, a
// coordinate's rows. The layout material's own record replaces these (E3 step 6, layouts).
enum {
    NEBULA_ROW_REGISTER = 0,       /* registers 1 to 3 of the stages */
    NEBULA_ROW_CONSTANT = 3,       /* constant colours 0 to 3 */
    NEBULA_ROW_MATERIAL_COLOR = 7, /* 2 */
    NEBULA_ROW_AMBIENT_COLOR = 9,  /* 2 */
    NEBULA_ROW_FOG = 11,           /* start, end, near, far */
    NEBULA_ROW_FOG_COLOR = 12,
    NEBULA_ROW_ALPHA_REF = 13,
    NEBULA_ROW_OVERRIDE = 14,      /* the replacing forms' values */
    NEBULA_ROW_SCALE = 1 << 16,    /* + coordinate: xy its scale, zw the size of the map of its number */
    NEBULA_ROW_WARP = 2 << 16,     /* + two per warp matrix */
    NEBULA_ROW_COORD = 3 << 16,    /* + three per coordinate */
};
