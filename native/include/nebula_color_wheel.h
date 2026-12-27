/* The colour picker of a mod's `color` option (luma.json format 1.2): the colour as hue, saturation, brightness and
 * opacity, its picture (the wheel, the two bars, the swatch and the palette), and what a press on the picture or an arrow
 * does. The host keeps the state and the value; the game draws the picture and sends where it is pressed. Plain C++, no
 * other header of ours: the host's tests read it too. */
#pragma once

#include <math.h>
#include <stdint.h>

namespace nebula_color {

struct Pick {
    float h = 0.0f;  /* 0 to 360 */
    float s = 0.0f;  /* 0 to 1 */
    float v = 0.0f;
    float a = 1.0f;
    bool alpha = false; /* the option takes opacity */
    int area = 0;       /* the part the arrows move: kWheel, kValue, kAlpha, kPalette */
};

enum Area { kWheel = 0, kValue = 1, kAlpha = 2, kPalette = 3, kAreas = 4 };

/* The picture, in its own pixels. The bars and the palette stand right of the wheel; without opacity the brightness bar
 * stands between the two bars' places. */
inline constexpr int kWidth = 746;
inline constexpr int kHeight = 420;
inline constexpr int kWheelX = 200, kWheelY = 210, kRadius = 188;
inline constexpr int kBarTop = 22, kBarBottom = 398, kBarWidth = 44;
inline constexpr int kValueLeft = 424, kValueAloneLeft = 456, kAlphaLeft = 492;
inline constexpr int kSwatchLeft = 578, kSwatchTop = 22, kSwatchSize = 156;
inline constexpr int kPaletteLeft = 572, kPaletteTop = 186, kCell = 56, kColumns = 3, kRows = 4, kChip = 44;

/* The palette: the twelve colours a Mii can have as its favourite, in the maker's order. */
inline constexpr uint32_t kColours[kColumns * kRows] = {0xD21E14, 0xFF6E19, 0xFFD820, 0x78D220, 0x007830, 0x0A48B4,
                                                        0x3CAADE, 0xF55A7D, 0x7328AD, 0x483818, 0xE0E0E0, 0x181814};

inline float clamp01(float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }
inline int byte_of(float x) { return static_cast<int>(clamp01(x) * 255.0f + 0.5f); }

inline void rgb_of(float h, float s, float v, float out[3]) {
    for (int i = 0; i < 3; ++i) {
        const float n = i == 0 ? 5.0f : i == 1 ? 3.0f : 1.0f;
        const float k = fmodf(n + h / 60.0f, 6.0f);
        float m = k < 4.0f - k ? k : 4.0f - k;
        m = m < 0.0f ? 0.0f : m > 1.0f ? 1.0f : m;
        out[i] = v - v * s * m;
    }
}

/* Takes a colour's red, green, blue and opacity; a grey keeps the hue it had, black its saturation too. */
inline void set_rgb(Pick& pick, int r, int g, int b, int a) {
    const float red = r / 255.0f, green = g / 255.0f, blue = b / 255.0f;
    const float high = red > green ? (red > blue ? red : blue) : (green > blue ? green : blue);
    const float low = red < green ? (red < blue ? red : blue) : (green < blue ? green : blue);
    const float span = high - low;
    pick.v = high;
    if (high > 0.0f) pick.s = span / high;
    if (span > 0.0f) {
        float h = high == red ? (green - blue) / span : high == green ? 2.0f + (blue - red) / span : 4.0f + (red - green) / span;
        h *= 60.0f;
        pick.h = h < 0.0f ? h + 360.0f : h;
    }
    pick.a = a / 255.0f;
}

inline int hex_digit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* "#RRGGBB" or "#RRGGBBAA" into the pick; false (nothing changed) for any other text. */
inline bool read_text(Pick& pick, const char* text) {
    int byte[4] = {0, 0, 0, 255};
    int length = 0;
    while (text != nullptr && text[length] != 0 && length <= 9) ++length;
    if ((length != 7 && length != 9) || text[0] != '#') return false;
    for (int i = 0; i < (length - 1) / 2; ++i) {
        const int high = hex_digit(text[1 + i * 2]), low = hex_digit(text[2 + i * 2]);
        if (high < 0 || low < 0) return false;
        byte[i] = high * 16 + low;
    }
    set_rgb(pick, byte[0], byte[1], byte[2], byte[3]);
    return true;
}

/* The value as the option keeps it, in capitals: "#RRGGBB", with opacity "#RRGGBBAA". `out` holds 10 bytes. */
inline void write_text(const Pick& pick, char* out) {
    float rgb[3];
    rgb_of(pick.h, pick.s, pick.v, rgb);
    const int byte[4] = {byte_of(rgb[0]), byte_of(rgb[1]), byte_of(rgb[2]), byte_of(pick.a)};
    const int count = pick.alpha ? 4 : 3;
    out[0] = '#';
    for (int i = 0; i < count; ++i) {
        out[1 + i * 2] = "0123456789ABCDEF"[byte[i] >> 4];
        out[2 + i * 2] = "0123456789ABCDEF"[byte[i] & 15];
    }
    out[1 + count * 2] = 0;
}

/* The arrows move to the next part, round: the opacity bar only where the option has it. */
inline void next_area(Pick& pick, int direction) {
    do {
        pick.area = (pick.area + direction + kAreas) % kAreas;
    } while (pick.area == kAlpha && !pick.alpha);
}

inline int value_left(const Pick& pick) { return pick.alpha ? kValueLeft : kValueAloneLeft; }

/* The palette colour the pick is exactly, -1 none. */
inline int palette_of(const Pick& pick) {
    float rgb[3];
    rgb_of(pick.h, pick.s, pick.v, rgb);
    const uint32_t now = static_cast<uint32_t>(byte_of(rgb[0]) << 16 | byte_of(rgb[1]) << 8 | byte_of(rgb[2]));
    for (int i = 0; i < kColumns * kRows; ++i) {
        if (kColours[i] == now) return i;
    }
    return -1;
}

inline void take_palette(Pick& pick, int at) {
    const uint32_t c = kColours[at];
    set_rgb(pick, static_cast<int>(c >> 16), static_cast<int>(c >> 8 & 255), static_cast<int>(c & 255), byte_of(pick.a));
}

/* An arrow in the part the arrows are on: dx 1 right, dy 1 up. */
inline void step(Pick& pick, int dx, int dy) {
    switch (pick.area) {
    case kWheel:
        pick.h = fmodf(pick.h + dx * 4.0f + 360.0f, 360.0f);
        pick.s = clamp01(pick.s + dy * 0.04f);
        break;
    case kValue: pick.v = clamp01(pick.v + (dx + dy) * 0.04f); break;
    case kAlpha: pick.a = clamp01(pick.a + (dx + dy) * 0.04f); break;
    default: {
        int at = palette_of(pick);
        if (at < 0) {
            take_palette(pick, 0);
            break;
        }
        at += dx - dy * kColumns;
        if (at >= 0 && at < kColumns * kRows) take_palette(pick, at);
        break;
    }
    }
}

/* The part of the picture at (x, y), -1 none. */
inline int area_at(const Pick& pick, float x, float y) {
    const float dx = x - kWheelX, dy = y - kWheelY;
    if (dx * dx + dy * dy <= (kRadius + 10.0f) * (kRadius + 10.0f)) return kWheel;
    const bool tall = y >= kBarTop - 10 && y <= kBarBottom + 10;
    if (tall && x >= value_left(pick) - 10 && x <= value_left(pick) + kBarWidth + 10) return kValue;
    if (tall && pick.alpha && x >= kAlphaLeft - 10 && x <= kAlphaLeft + kBarWidth + 10) return kAlpha;
    if (x >= kPaletteLeft && x < kPaletteLeft + kColumns * kCell && y >= kPaletteTop && y < kPaletteTop + kRows * kCell) return kPalette;
    return -1;
}

/* A press or a drag at (x, y) in the part `area` (where it began): the colour under it, the edge's past the part. */
inline void press(Pick& pick, int area, float x, float y) {
    if (area < 0 || area >= kAreas || (area == kAlpha && !pick.alpha)) return;
    pick.area = area;
    const float along = clamp01((kBarBottom - y) / static_cast<float>(kBarBottom - kBarTop));
    if (area == kWheel) {
        const float dx = x - kWheelX, dy = y - kWheelY;
        pick.s = clamp01(sqrtf(dx * dx + dy * dy) / kRadius);
        const float h = atan2f(-dy, dx) * 57.2957795f;
        pick.h = h < 0.0f ? h + 360.0f : h;
    } else if (area == kValue) {
        pick.v = along;
    } else if (area == kAlpha) {
        pick.a = along;
    } else {
        int column = static_cast<int>((x - kPaletteLeft) / kCell), row = static_cast<int>((y - kPaletteTop) / kCell);
        column = column < 0 ? 0 : column >= kColumns ? kColumns - 1 : column;
        row = row < 0 ? 0 : row >= kRows ? kRows - 1 : row;
        take_palette(pick, row * kColumns + column);
    }
}

/* --- The picture: RGBA8, kWidth by kHeight, clear around what is drawn. --- */

inline void blend(uint8_t* at, float r, float g, float b, float cover) {
    if (cover <= 0.0f) return;
    cover = cover > 1.0f ? 1.0f : cover;
    const float under = at[3] / 255.0f;
    const float out = cover + under * (1.0f - cover);
    const float rgb[3] = {r, g, b};
    for (int i = 0; i < 3; ++i) {
        at[i] = static_cast<uint8_t>(byte_of((rgb[i] * cover + at[i] / 255.0f * under * (1.0f - cover)) / out));
    }
    at[3] = static_cast<uint8_t>(byte_of(out));
}

/* How far outside a rounded box (its centre, half sides and corner radius) a point is; negative inside. */
inline float box_distance(float x, float y, float cx, float cy, float hw, float hh, float radius) {
    const float qx = fabsf(x - cx) - (hw - radius), qy = fabsf(y - cy) - (hh - radius);
    const float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;
    const float inside = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (inside < 0.0f ? inside : 0.0f) - radius;
}

/* A marker: a white ring with the menu's ink around it, at (x, y). */
inline void marker(float px, float py, float x, float y, float radius, const float ink[3], uint8_t* at) {
    const float d = sqrtf((px - x) * (px - x) + (py - y) * (py - y));
    blend(at, ink[0], ink[1], ink[2], 4.5f - fabsf(d - radius) + 0.5f);
    blend(at, 1.0f, 1.0f, 1.0f, 2.5f - fabsf(d - radius) + 0.5f);
}

/* `ring` and `ink`: the menu's focus ring and text colours, 0xRRGGBBAA. The rows `from` to `to` (excluded). */
inline void draw(const Pick& pick, uint32_t ring, uint32_t ink, uint8_t* rgba, int from = 0, int to = kHeight) {
    const float focus[3] = {(ring >> 24 & 255) / 255.0f, (ring >> 16 & 255) / 255.0f, (ring >> 8 & 255) / 255.0f};
    const float dark[3] = {(ink >> 24 & 255) / 255.0f, (ink >> 16 & 255) / 255.0f, (ink >> 8 & 255) / 255.0f};
    float now[3], full[3];
    rgb_of(pick.h, pick.s, pick.v, now);
    rgb_of(pick.h, pick.s, 1.0f, full);
    const float opacity = pick.alpha ? pick.a : 1.0f;
    const float hue = pick.h / 57.2957795f;
    const float markX = kWheelX + cosf(hue) * pick.s * kRadius, markY = kWheelY - sinf(hue) * pick.s * kRadius;
    const int picked = palette_of(pick);
    const float valueX = value_left(pick) + kBarWidth * 0.5f, alphaX = kAlphaLeft + kBarWidth * 0.5f;
    const float barY = (kBarTop + kBarBottom) * 0.5f, barHalf = (kBarBottom - kBarTop) * 0.5f;
    for (int y = from; y < to; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            uint8_t* const at = rgba + (static_cast<size_t>(y) * kWidth + x) * 4;
            at[0] = at[1] = at[2] = at[3] = 0;
            const float px = x + 0.5f, py = y + 0.5f;
            const float check = ((x / 11 + y / 11) & 1) != 0 ? 0.78f : 0.96f;
            if (px < kValueLeft - 14) {
                const float dx = px - kWheelX, dy = py - kWheelY;
                const float d = sqrtf(dx * dx + dy * dy);
                if (d < kRadius + 10) {
                    if (d < kRadius + 1) {
                        float h = atan2f(-dy, dx) * 57.2957795f, rgb[3];
                        rgb_of(h < 0.0f ? h + 360.0f : h, d > kRadius ? 1.0f : d / kRadius, pick.v, rgb);
                        blend(at, rgb[0], rgb[1], rgb[2], kRadius - d + 0.5f);
                    }
                    if (pick.area == kWheel) blend(at, focus[0], focus[1], focus[2], 2.5f - fabsf(d - (kRadius + 6)) + 0.5f);
                    marker(px, py, markX, markY, 11.0f, dark, at);
                }
                continue;
            }
            for (int bar = 0; bar < (pick.alpha ? 2 : 1); ++bar) {
                const float cx = bar == 0 ? valueX : alphaX;
                if (fabsf(px - cx) > kBarWidth * 0.5f + 12) continue;
                const float d = box_distance(px, py, cx, barY, kBarWidth * 0.5f, barHalf, 14.0f);
                const float along = clamp01((kBarBottom - py) / (kBarBottom - kBarTop));
                if (bar == 0) {
                    blend(at, full[0] * along, full[1] * along, full[2] * along, 0.5f - d);
                } else {
                    blend(at, check, check, check, 0.5f - d);
                    blend(at, now[0], now[1], now[2], (0.5f - d > 1.0f ? 1.0f : 0.5f - d) * along);
                }
                if (pick.area == (bar == 0 ? kValue : kAlpha)) blend(at, focus[0], focus[1], focus[2], 2.5f - fabsf(d - 6.0f) + 0.5f);
                const float level = kBarBottom - (bar == 0 ? pick.v : pick.a) * (kBarBottom - kBarTop);
                const float m = box_distance(px, py, cx, level, kBarWidth * 0.5f + 5, 8.0f, 8.0f);
                // The handle's inside is the colour as it stands (the opacity bar's over the checks), not the bar behind.
                if (bar == 0) {
                    blend(at, now[0], now[1], now[2], -m - 3.0f);
                } else {
                    blend(at, check, check, check, -m - 3.0f);
                    blend(at, now[0], now[1], now[2], (-m - 3.0f > 1.0f ? 1.0f : -m - 3.0f) * opacity);
                }
                blend(at, dark[0], dark[1], dark[2], 2.0f - fabsf(m) + 0.5f);
                blend(at, 1.0f, 1.0f, 1.0f, 2.0f - fabsf(m + 3.0f) + 0.5f);
            }
            if (px >= kSwatchLeft - 1 && py < kSwatchTop + kSwatchSize + 1) {
                const float d = box_distance(px, py, kSwatchLeft + kSwatchSize * 0.5f, kSwatchTop + kSwatchSize * 0.5f,
                                             kSwatchSize * 0.5f, kSwatchSize * 0.5f, 22.0f);
                blend(at, check, check, check, 0.5f - d);
                blend(at, now[0], now[1], now[2], (0.5f - d > 1.0f ? 1.0f : 0.5f - d) * opacity);
            }
            if (px >= kPaletteLeft - 8 && py >= kPaletteTop - 8) {
                const int column = static_cast<int>((px - kPaletteLeft) / kCell), row = static_cast<int>((py - kPaletteTop) / kCell);
                if (px >= kPaletteLeft && column < kColumns && py >= kPaletteTop && row < kRows) {
                    const int i = row * kColumns + column;
                    const float d = box_distance(px, py, kPaletteLeft + column * kCell + kCell * 0.5f,
                                                 kPaletteTop + row * kCell + kCell * 0.5f, kChip * 0.5f, kChip * 0.5f, 12.0f);
                    const uint32_t c = kColours[i];
                    blend(at, (c >> 16) / 255.0f, (c >> 8 & 255) / 255.0f, (c & 255) / 255.0f, 0.5f - d);
                    if (i == picked) {
                        blend(at, dark[0], dark[1], dark[2], 2.0f - fabsf(d - 3.0f) + 0.5f);
                    }
                }
                if (pick.area == kPalette) {
                    const float d = box_distance(px, py, kPaletteLeft + kColumns * kCell * 0.5f, kPaletteTop + kRows * kCell * 0.5f,
                                                 kColumns * kCell * 0.5f + 2, kRows * kCell * 0.5f + 2, 18.0f);
                    blend(at, focus[0], focus[1], focus[2], 2.5f - fabsf(d - 2.0f) + 0.5f);
                }
            }
        }
    }
}

/* The state as the host sends it to the game, and back: "h s v a alpha area", in thousandths where a fraction. */
inline void write_state(const Pick& pick, char* out) { /* holds 64 bytes */
    const int parts[6] = {static_cast<int>(pick.h * 1000.0f + 0.5f), static_cast<int>(pick.s * 1000.0f + 0.5f),
                          static_cast<int>(pick.v * 1000.0f + 0.5f), static_cast<int>(pick.a * 1000.0f + 0.5f),
                          pick.alpha ? 1 : 0, pick.area};
    int used = 0;
    for (int i = 0; i < 6; ++i) {
        char digits[12];
        int n = 0, value = parts[i];
        do {
            digits[n++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value > 0);
        while (n > 0) out[used++] = digits[--n];
        out[used++] = i == 5 ? '\0' : ' ';
    }
}

inline bool read_state(Pick& pick, const char* text) {
    int parts[6] = {};
    int count = 0;
    for (const char* p = text; p != nullptr && *p != 0 && count < 6; ++count) {
        if (*p < '0' || *p > '9') return false;
        while (*p >= '0' && *p <= '9' && parts[count] < 10000000) parts[count] = parts[count] * 10 + (*p++ - '0');
        if (*p == ' ') ++p;
    }
    if (count != 6) return false;
    pick.h = fmodf(parts[0] / 1000.0f, 360.0f);
    pick.s = clamp01(parts[1] / 1000.0f);
    pick.v = clamp01(parts[2] / 1000.0f);
    pick.a = clamp01(parts[3] / 1000.0f);
    pick.alpha = parts[4] != 0;
    pick.area = parts[5] % kAreas;
    return true;
}

/* A press sent to the host: its part and its place in the picture's pixels. */
inline int pack_press(int area, int x, int y) {
    x = x < 0 ? 0 : x > 4095 ? 4095 : x;
    y = y < 0 ? 0 : y > 4095 ? 4095 : y;
    return area << 24 | x << 12 | y;
}

}  // namespace nebula_color
