// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What a sun ray keeps of its light through thin sheets, for the sun pass (rt_sun.hlsl) and the reference (rt_reference.hlsl).
#ifndef NEBULA_RT_SHEETS_HLSLI
#define NEBULA_RT_SHEETS_HLSLI
// A sheet under other sheets (a petal in a bed of flowers, a leaf under leaves) takes what comes through them: each of
// up to three passes its record's share, anything else on the way stops the ray. Stopped whole by the first petal over
// it, two petals in three of a flower bed had no sun and yellow flowers read olive.
static const uint kSheetLayers = 3u;
float sheet_share(uint item) {
    const uint named = g_items.Load(g_at.x + item * kItemBytes + 72u);
    if ((named & kRtRecordFlag) == 0u) {
        return 0.0f;
    }
    const uint record = (named & ~kRtRecordFlag) * 64u;
    if (!rt_record_thin(g_items.Load(record))) {
        return 0.0f;
    }
    const uint w = g_items.Load(record + 28u);  // the share through it (pbr_colour10's packing)
    const float3 root = float3(w & 1023u, (w >> 10u) & 1023u, (w >> 20u) & 1023u) / 1023.0f;
    return dot(root * root, float3(0.2126f, 0.7152f, 0.0722f));
}
float through_sheets(float3 from, float3 toward, float first, uint met, uint own) {
    float share = sheet_share(met), past = first;
    for (uint layer = 1u; layer < kSheetLayers && share > 0.0f; ++layer) {
        past += kCardClear;
        uint next;
        const float more = occluder_at_but(from + toward * past, toward, 200000.0f, kMaskSolid | kMaskCutout | kMaskShadowOnly | kMaskGlow, false, own, next);
        if (more < 0.0f) {
            break;
        }
        share *= sheet_share(next);
        past += more;
    }
    return share;
}
#endif
