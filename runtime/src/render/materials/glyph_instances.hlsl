// SPDX-License-Identifier: GPL-3.0-only
// The font material's vertex stage for instanced glyphs (NEBULA_ITEM_INSTANCES, CharWriter's runs): each instance
// is a glyph (NebulaGlyphInstance, three rows from the instance table's z), its six vertices the quad's two triangles
// (corners 0, 1, 2 and 0, 2, 3: top left, top right, bottom right, bottom left). A corner's place in the draw matrix's
// plane, its sheet coordinate and its colour come from the glyph's rows. The pixel stage is font_text.hlsl's.
#define NATIVE_OWN_VERTEX 1
#include "font_text.hlsl"

struct GlyphVertexIn {
    uint vertex : SV_VertexID;
    uint instance : SV_InstanceID;
};

NativeVaryings native_vs(GlyphVertexIn input) {
    const uint at = instances[draw_first_instance].z + input.instance * 3u;
    const uint corner = input.vertex < 3u ? input.vertex : (input.vertex == 3u ? 0u : input.vertex - 2u);
    const bool right = corner == 1u || corner == 2u;
    const bool bottom = corner >= 2u;
    const float4 box = rows[at];
    const float4 st = rows[at + 1u];
    const uint4 words = asuint(rows[at + 2u]);
    // Selects, not an indexed vector: some drivers put an indexed one in private memory.
    const uint word = corner == 0u ? words.x : (corner == 1u ? words.y : (corner == 2u ? words.z : words.w));
    // A ring past the field's end (form.w texels): the quad is that much wider on every side, and the pixel stage has the
    // glyph's own cell to end its field at.
    const float2 wider = material.form.w;
    const float2 texels = max(abs(st.zw - st.xy) * material.form.yz, 1e-5);
    const float2 side = float2(right ? 1.0 : -1.0, bottom ? 1.0 : -1.0);
    const float2 corner_at = float2(right ? box.z : box.x, bottom ? box.w : box.y) + side * wider * (box.zw - box.xy) / texels;
    const float2 corner_uv = float2(right ? st.z : st.x, bottom ? st.w : st.y) + side * wider * (st.zw - st.xy) / texels;
    const float3 pos = float3(corner_at, 0.0);
    const Place place = native_place_moved(pos, pos, 0u, 0u);
    NativeVaryings o = (NativeVaryings)0;
    PLACE_OUT(o, place);
    o.color = float4(uint4(word >> 24u, word >> 16u, word >> 8u, word) & 255u) / 255.0;
    if (material.form.x == 2.0) {
        // An icon: its rows' first (named from the run's), how many layers, and its size in its own pixels.
        o.uv[0] = float4(right ? st.z : 0.0, bottom ? st.w : 0.0, 1.0, 0.0);
        o.uv[1] = float4(float(instances[draw_first_instance].z) + st.x, st.y, 0.0, 0.0);
    } else {
        o.uv[0] = float4(corner_uv, 1.0, 0.0);
        o.uv[1] = st;
    }
    return o;
}
