#pragma once

// The row numbers a layout material names its constant rows by (Game/Ui/Material.cpp: a layout's forms list their rows by
// them, from the importer's layout data). A model file holds none: its rows are CBLK and CROW (FRAME-MODEL 2.11). A row is
// a kind and an index, kind << 16 | index: kind 0 the fixed rows, then a coordinate's scale, a warp matrix's rows, a
// coordinate's rows. The layout material's own record replaces these (E3 step 6, layouts).
enum {
    LAYOUT_ROW_REGISTER = 0,       /* registers 1 to 3 of the stages */
    LAYOUT_ROW_CONSTANT = 3,       /* constant colours 0 to 3 */
    LAYOUT_ROW_MATERIAL_COLOR = 7, /* 2 */
    LAYOUT_ROW_AMBIENT_COLOR = 9,  /* 2 */
    LAYOUT_ROW_FOG = 11,           /* start, end, near, far */
    LAYOUT_ROW_FOG_COLOR = 12,
    LAYOUT_ROW_ALPHA_REF = 13,
    LAYOUT_ROW_OVERRIDE = 14,      /* the replacing forms' values */
    LAYOUT_ROW_SCALE = 1 << 16,    /* + coordinate: xy its scale, zw the size of the map of its number */
    LAYOUT_ROW_WARP = 2 << 16,     /* + two per warp matrix */
    LAYOUT_ROW_COORD = 3 << 16,    /* + three per coordinate */
};
