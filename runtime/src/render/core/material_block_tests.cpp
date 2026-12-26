// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Step 3's engine on the render thread (material_block.h, FRAME-MODEL 2.11, R3.2d's proof 1): a form's block from its
// registered rows (CBLK) and CROW with a set of sources equals the rows each row's source gives for the same values (the
// material's own, then the draw's own values over them); between two steps the mixed block equals the mix of the whole block (each component, a coordinate's matrix by tex_matrix_at),
// a row whose source held its value staying exact. The instances' values are kept by the list that wrote them: a walk
// between two lists reads each as it stood at each, a first write starts an instance over, and old values and idle
// instances go.

#include "render/core/material_block.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

using namespace galaxy::render::core;
using galaxy::render::TexWrap;
using galaxy::render::TextureSampler;

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

#ifdef GALAXY_DRAW_WALKER_CPP
// draw_walker.cpp with its lines ended by \n alone (a Windows checkout may end them with \r\n).
std::string draw_walker_text() {
    std::ifstream file(GALAXY_DRAW_WALKER_CPP, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
}
#endif

NebulaModelRowSource row_source(std::uint8_t source, std::uint32_t index, std::uint8_t rows = 1u, std::uint8_t part = 0u,
                                std::uint8_t flags = 0u) {
    NebulaModelRowSource s{};
    s.source = source;
    s.index = index;
    s.rows = rows;
    s.part = part;
    s.flags = flags;
    return s;
}

// A form of every kind of row: register 1, constant 2, material colour 0, ambient 1, fog, fog colour, the alpha reference,
// the replacing pass's values, map 0's size, a warp row, coordinate 0's three rows.
constexpr std::uint32_t kRows = 13u;
const NebulaModelRowSource kSources[kRows] = {
    row_source(NEBULA_SOURCE_REGISTER, 1u, 1u, 0u, NEBULA_SOURCE_AT_LOAD),
    row_source(NEBULA_SOURCE_CONSTANT, 2u, 1u, 0u, NEBULA_SOURCE_AT_LOAD),
    row_source(NEBULA_SOURCE_MATERIAL_COLOR, 0u, 1u, 0u, NEBULA_SOURCE_AT_LOAD),
    row_source(NEBULA_SOURCE_AMBIENT, 1u),
    row_source(NEBULA_SOURCE_FOG, 0u, 1u, 0u, NEBULA_SOURCE_AT_LOAD),
    row_source(NEBULA_SOURCE_FOG_COLOR, 0u, 1u, 0u, NEBULA_SOURCE_AT_LOAD),
    row_source(NEBULA_SOURCE_NONE, 0u, 1u, 0u, NEBULA_SOURCE_AT_LOAD),
    row_source(NEBULA_SOURCE_PASS, 0u, 1u, 0u, NEBULA_SOURCE_AT_LOAD),
    row_source(NEBULA_SOURCE_MAP_SIZE, 0u, 1u, 0u, NEBULA_SOURCE_AT_LOAD),
    row_source(NEBULA_SOURCE_WARP, 0u, 2u, 0u, NEBULA_SOURCE_AT_LOAD),
    row_source(NEBULA_SOURCE_COORD, 0u, 3u, 0u),
    row_source(NEBULA_SOURCE_COORD, 0u, 3u, 1u),
    row_source(NEBULA_SOURCE_COORD, 0u, 3u, 2u),
};
const std::uint32_t kCoordRows[1] = {10u};

// A material's values, as today's fill reads them.
struct Values {
    float reg[3][4], constant[4][4], color[2][4], ambient[2][4], fog[2][4], alpha[4], pass[4], scale[4], warp[4], coord[3][4];
};

Values values_a() {
    Values v{};
    for (unsigned r = 0; r < 3u; ++r) {
        for (unsigned c = 0; c < 4u; ++c) {
            v.reg[r][c] = 0.1f * static_cast<float>(r + 1u) + 0.01f * static_cast<float>(c);
            v.coord[r][c] = r == c ? 1.0f : 0.0f;
        }
    }
    for (unsigned r = 0; r < 4u; ++r) {
        for (unsigned c = 0; c < 4u; ++c) {
            v.constant[r][c] = 0.2f + 0.05f * static_cast<float>(r) + 0.003f * static_cast<float>(c);
        }
    }
    const float color[2][4] = {{0.5f, 0.25f, 0.125f, 1.0f}, {0.75f, 0.5f, 0.25f, 0.5f}};
    const float ambient[2][4] = {{0.2f, 0.2f, 0.3f, 1.0f}, {0.1f, 0.4f, 0.6f, 1.0f}};
    const float fog[2][4] = {{10.0f, 900.0f, 1.0f, 10000.0f}, {0.6f, 0.7f, 0.8f, 2.0f}};
    std::memcpy(v.color, color, sizeof(color));
    std::memcpy(v.ambient, ambient, sizeof(ambient));
    std::memcpy(v.fog, fog, sizeof(fog));
    const float alpha[4] = {128.0f / 255.0f, 0.0f, 0.0f, 0.0f};
    const float scale[4] = {64.0f, 32.0f, 64.0f, 32.0f};
    const float warp[4] = {0.5f, 0.0f, 0.0f, 0.0f};
    std::memcpy(v.alpha, alpha, sizeof(alpha));
    std::memcpy(v.scale, scale, sizeof(scale));
    std::memcpy(v.warp, warp, sizeof(warp));
    v.coord[0][3] = 0.25f;  // a scroll
    return v;
}

// The form's rows as its sources give them: each row its source's value.
void fill(const Values& v, float (*out)[4]) {
    std::memcpy(out[0], v.reg[1], 16u);
    std::memcpy(out[1], v.constant[2], 16u);
    std::memcpy(out[2], v.color[0], 16u);
    std::memcpy(out[3], v.ambient[1], 16u);
    std::memcpy(out[4], v.fog[0], 16u);
    std::memcpy(out[5], v.fog[1], 16u);
    std::memcpy(out[6], v.alpha, 16u);
    std::memset(out[7], 0, 16u);  // the replacing pass's row: zeros until a pass writes it
    std::memcpy(out[8], v.scale, 16u);
    std::memcpy(out[9], v.warp, 16u);
    std::memcpy(out[10], v.coord, 48u);
}

// What the cook writes: CBLK holds the rows it knows at load, zeros for the ambient pair and a coordinate's matrix.
void cblk(const Values& loaded, float (*out)[4]) {
    fill(loaded, out);
    std::memset(out[3], 0, 16u);
    std::memset(out[10], 0, 48u);
}

// An instance's values as the list carries them: every source the form names that a write can change.
std::vector<NebulaFrameSource> sources_of(const Values& v, std::uint32_t instance, std::vector<float>& rows, bool first) {
    std::vector<NebulaFrameSource> out;
    const auto add = [&](std::uint8_t source, std::uint32_t index, std::uint8_t count, const float* value) {
        NebulaFrameSource s{};
        s.instance = instance;
        s.source = source;
        s.index = index;
        s.rows = count;
        s.flags = first && out.empty() ? NEBULA_FRAME_SOURCE_FIRST : 0u;
        s.value = static_cast<std::uint32_t>(rows.size() / 4u);
        rows.insert(rows.end(), value, value + count * 4u);
        out.push_back(s);
    };
    add(NEBULA_SOURCE_REGISTER, 1u, 1u, v.reg[1]);
    add(NEBULA_SOURCE_CONSTANT, 2u, 1u, v.constant[2]);
    add(NEBULA_SOURCE_MATERIAL_COLOR, 0u, 1u, v.color[0]);
    add(NEBULA_SOURCE_FOG, 0u, 1u, v.fog[0]);
    add(NEBULA_SOURCE_FOG_COLOR, 0u, 1u, v.fog[1]);
    add(NEBULA_SOURCE_MAP_SIZE, 0u, 1u, v.scale);
    add(NEBULA_SOURCE_COORD, 0u, 3u, v.coord[0]);
    return out;
}

// A list carrying `sources` with `rows` as its values, and one record naming `instance`.
struct TestList {
    NebulaFrameList list{};
    NebulaFrameConstants record{};
    std::vector<NebulaFrameSource> sources;
    std::vector<float> rows;
    void make(std::uint32_t instance) {
        record.slot = 0u;
        record.instance = instance;
        record.ambient = NEBULA_NONE32;
        record.camera = NEBULA_NONE32;
        list.constants = &record;
        list.constants_count = 1u;
        list.sources = sources.data();
        list.source_count = static_cast<std::uint32_t>(sources.size());
        list.source_values = reinterpret_cast<const float (*)[4]>(rows.data());
        list.source_value_count = static_cast<std::uint32_t>(rows.size() / 4u);
    }
};

bool same_rows(const float (*a)[4], const float (*b)[4], std::uint32_t count) {
    return std::memcmp(a, b, std::size_t{count} * 16u) == 0;
}

void block_equals_fill_and_edits() {
    const Values loaded = values_a();
    float base[kRows][4];
    cblk(loaded, base);

    // A material written since its load: other register, colour, fog, size and a scrolled, scaled matrix.
    Values written = loaded;
    written.reg[1][0] = 0.9f;
    written.color[0][2] = 0.0f;
    written.fog[0][1] = 1200.0f;
    written.scale[0] = 128.0f;
    written.coord[0][3] = 0.75f;
    written.coord[1][1] = 2.0f;

    MaterialInstances instances;
    std::vector<std::uint32_t> forgotten;
    TestList list;
    list.sources = sources_of(written, 7u, list.rows, true);
    list.make(7u);
    instances.arrive(list.list, 1u, forgotten);
    const float ambient[2][4] = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.3f, 0.3f, 0.3f, 1.0f}};

    BlockValues v;
    v.instance = instances.at(7u, 1u);
    v.ambient = ambient;
    v.source_values = list.list.source_values;
    v.source_value_count = list.list.source_value_count;
    float block[kRows][4];
    build_block(base, kSources, kRows, v, block);

    Values expected_values = written;
    std::memcpy(expected_values.ambient, ambient, sizeof(ambient));
    float expected[kRows][4];
    fill(expected_values, expected);
    check(same_rows(block, expected, kRows), "an instance's block is today's fill of its values");

    // A draw's own values over them (MaterialDraw's edits): a register, the ambient, the pass's values, coordinate 0.
    std::vector<float> own_rows(list.rows);
    std::vector<NebulaFrameSource> own;
    const auto add_own = [&](std::uint8_t source, std::uint32_t index, std::uint8_t count, const float* value) {
        NebulaFrameSource s{};
        s.instance = NEBULA_NONE32;
        s.source = source;
        s.index = index;
        s.rows = count;
        s.value = static_cast<std::uint32_t>(own_rows.size() / 4u);
        own_rows.insert(own_rows.end(), value, value + count * 4u);
        own.push_back(s);
    };
    const float reg[4] = {1.0f, 0.0f, 0.5f, 1.0f};
    const float amb[4] = {0.9f, 0.8f, 0.7f, 1.0f};
    const float pass[4] = {5.0f, 0.5f, 0.25f, -1.0f};
    const float coord[3][4] = {{0.5f, 0.0f, 0.0f, 0.1f}, {0.0f, 0.5f, 0.0f, 0.2f}, {0.0f, 0.0f, 1.0f, 0.0f}};
    add_own(NEBULA_SOURCE_REGISTER, 1u, 1u, reg);
    add_own(NEBULA_SOURCE_AMBIENT, 1u, 1u, amb);
    add_own(NEBULA_SOURCE_PASS, 0u, 1u, pass);
    add_own(NEBULA_SOURCE_COORD, 0u, 3u, coord[0]);
    v.sources = own.data();
    v.source_count = static_cast<std::uint32_t>(own.size());
    v.source_values = reinterpret_cast<const float (*)[4]>(own_rows.data());
    v.source_value_count = static_cast<std::uint32_t>(own_rows.size() / 4u);
    build_block(base, kSources, kRows, v, block);
    std::memcpy(expected[0], reg, 16u);
    std::memcpy(expected[3], amb, 16u);
    std::memcpy(expected[7], pass, 16u);
    std::memcpy(expected[10], coord, 48u);
    check(same_rows(block, expected, kRows), "a draw's own values go over the instance's as today's edits do");

    // A material as it was loaded, with no instance: CBLK's rows and the ambient pair; its matrix rows are the game's
    // at registration (here the identity with its scroll).
    float registered[kRows][4];
    cblk(loaded, registered);
    std::memcpy(registered[10], loaded.coord, 48u);
    BlockValues plain;
    plain.ambient = ambient;
    build_block(registered, kSources, kRows, plain, block);
    Values loaded_ambient = loaded;
    std::memcpy(loaded_ambient.ambient, ambient, sizeof(ambient));
    fill(loaded_ambient, expected);
    check(same_rows(block, expected, kRows), "a loaded material's block is today's fill");
}

// Today's mix of a whole block between two steps (the walk before R3.2d).
void todays_mix(const float (*a)[4], const float (*b)[4], float t, float (*out)[4]) {
    const float* pa = &a[0][0];
    const float* pb = &b[0][0];
    float* po = &out[0][0];
    for (std::uint32_t i = 0; i < kRows * 4u; ++i) {
        po[i] = std::isfinite(pa[i]) && std::isfinite(pb[i]) ? pa[i] + (pb[i] - pa[i]) * t : pb[i];
    }
    const std::uint32_t row = kCoordRows[0];
    bool spatial = false;
    for (unsigned c = 0; c < 12u; ++c) {
        spatial = spatial || ((c & 3u) != 3u && (&a[row][0])[c] != (&b[row][0])[c]);
    }
    galaxy::render::tex_matrix_at(&a[row][0], &b[row][0], spatial, t, &out[row][0]);
}

void mix_equals_todays() {
    const Values loaded = values_a();
    float base[kRows][4];
    cblk(loaded, base);
    Values step1 = loaded;
    Values step2 = loaded;
    step2.reg[1][0] = 0.3f;    // a colour moves
    step2.coord[0][3] = 0.5f;  // the scroll moves
    step2.fog[0][1] = 950.0f;

    MaterialInstances instances;
    std::vector<std::uint32_t> forgotten;
    TestList first, second;
    first.sources = sources_of(step1, 3u, first.rows, true);
    first.make(3u);
    second.sources = sources_of(step2, 3u, second.rows, false);
    // Only what took another value rides in the second list.
    std::vector<NebulaFrameSource> changed;
    for (const NebulaFrameSource& s : second.sources) {
        if (s.source == NEBULA_SOURCE_REGISTER || s.source == NEBULA_SOURCE_COORD || s.source == NEBULA_SOURCE_FOG) {
            changed.push_back(s);
        }
    }
    second.sources = changed;
    second.make(3u);
    instances.arrive(first.list, 10u, forgotten);
    instances.arrive(second.list, 11u, forgotten);
    check(instances.at(3u, 10u) != instances.at(3u, 11u), "a list that wrote an instance keeps it apart from the one before");
    check(instances.at(3u, 9u) == nullptr, "before its first write an instance has no values");

    float a[kRows][4], b[kRows][4], mixed[kRows][4], today[kRows][4];
    BlockValues va;
    va.instance = instances.at(3u, 10u);
    BlockValues vb;
    vb.instance = instances.at(3u, 11u);
    build_block(base, kSources, kRows, va, a);
    build_block(base, kSources, kRows, vb, b);
    float fa[kRows][4], fb[kRows][4];
    Values sa = step1, sb = step2;
    std::memset(sa.ambient, 0, sizeof(sa.ambient));
    std::memset(sb.ambient, 0, sizeof(sb.ambient));
    fill(sa, fa);
    fill(sb, fb);
    check(same_rows(a, fa, kRows) && same_rows(b, fb, kRows), "each step's block is that step's fill");
    for (const float t : {0.0f, 0.25f, 0.5f, 0.875f, 1.0f}) {
        mix_block(a, b, kRows, kCoordRows, 1u, t, mixed);
        todays_mix(fa, fb, t, today);
        // The rows that moved mix as today; the rows that held stay exact (today's mix gives them back unchanged too).
        bool same = true;
        for (std::uint32_t r = 0; r < kRows; ++r) {
            same = same && std::memcmp(mixed[r], today[r], 16u) == 0;
        }
        check(same, "the mixed block is today's mix of the whole block");
    }

    // A matrix that held between the steps is the step's own, to the bit (today's mixed it with itself).
    Values held = step2;
    held.reg[1][0] = 0.6f;
    TestList third;
    third.sources = sources_of(held, 3u, third.rows, false);
    std::vector<NebulaFrameSource> one;
    for (const NebulaFrameSource& s : third.sources) {
        if (s.source == NEBULA_SOURCE_REGISTER) {
            one.push_back(s);
        }
    }
    third.sources = one;
    third.make(3u);
    instances.arrive(third.list, 12u, forgotten);
    BlockValues vc;
    vc.instance = instances.at(3u, 12u);
    float c[kRows][4];
    build_block(base, kSources, kRows, vc, c);
    mix_block(b, c, kRows, kCoordRows, 1u, 0.5f, mixed);
    check(std::memcmp(mixed[10], c[10], 48u) == 0, "a matrix that held is exact");
    check(mixed[0][0] == 0.3f + (0.6f - 0.3f) * 0.5f, "the register that moved is mixed");
}

void versions_and_forgetting() {
    MaterialInstances instances;
    std::vector<std::uint32_t> forgotten;
    const Values v = values_a();
    TestList first;
    first.sources = sources_of(v, 5u, first.rows, true);
    first.make(5u);
    instances.arrive(first.list, 1u, forgotten);
    Values w = v;
    w.reg[1][1] = 0.0f;
    TestList second;
    second.sources = sources_of(w, 5u, second.rows, false);
    second.sources.resize(1u);
    second.make(5u);
    instances.arrive(second.list, 2u, forgotten);
    const InstanceValues* at1 = instances.at(5u, 1u);
    const InstanceValues* at2 = instances.at(5u, 2u);
    check(at1 != nullptr && at2 != nullptr && at1 != at2, "each list's values are kept apart");
    check(at2->find(source_key(NEBULA_SOURCE_CONSTANT, 2u)) != nullptr, "a later list keeps what it did not write");
    instances.keep_from(2u);
    check(instances.at(5u, 1u) == nullptr && instances.at(5u, 2u) == at2, "values no held list reads go");

    // A first write starts the instance over: what it no longer names is gone.
    TestList again;
    again.sources = sources_of(v, 5u, again.rows, true);
    again.sources.resize(1u);
    again.make(5u);
    instances.arrive(again.list, 3u, forgotten);
    check(instances.at(5u, 3u)->values.size() == 1u, "a first write starts its record over");

    // An instance no list names for NEBULA_INSTANCE_FORGET_LISTS lists is forgotten.
    TestList empty;
    empty.make(NEBULA_NONE32);
    for (std::uint32_t serial = 4u; serial < 4u + NEBULA_INSTANCE_FORGET_LISTS + 70u; ++serial) {
        instances.arrive(empty.list, serial, forgotten);
    }
    check(instances.at(5u, 5000u) == nullptr && forgotten.size() == 1u && forgotten[0] == 5u, "an idle instance is forgotten");
    // One named all along is kept.
    TestList named;
    named.sources = sources_of(v, 6u, named.rows, true);
    named.make(6u);
    instances.arrive(named.list, 2000u, forgotten);
    TestList naming;
    naming.make(6u);
    for (std::uint32_t serial = 2001u; serial < 2001u + NEBULA_INSTANCE_FORGET_LISTS + 70u; ++serial) {
        instances.arrive(naming.list, serial, forgotten);
    }
    check(instances.at(6u, 5000u) != nullptr, "an instance the lists name is kept");
}

// R3.7: a billboard's coordinate rows turned by a view as the game turned them by the step's view before this step (the same
// products in the same order: equal to the bit), a position taking the view's translation, a direction not; rows
// unmarked stay as they are.
void eye_rows_turn_as_the_game() {
    const float view[3][4] = {{0.6f, -0.8f, 0.0f, 3.5f}, {0.8f, 0.6f, 0.0f, -2.25f}, {0.0f, 0.0f, 1.0f, 7.0f}};
    const float matrix[3][4] = {{0.5f, 0.0f, 0.25f, 0.125f}, {0.0f, -0.5f, 0.75f, 0.5f}, {1.0f, 2.0f, 3.0f, 4.0f}};
    const NebulaModelRowSource sources[4] = {
        row_source(NEBULA_SOURCE_COORD, 0u, 3u, 0u, NEBULA_SOURCE_EYE_ON_BILLBOARD | NEBULA_SOURCE_EYE_POSITION),
        row_source(NEBULA_SOURCE_COORD, 0u, 3u, 1u, NEBULA_SOURCE_EYE_ON_BILLBOARD | NEBULA_SOURCE_EYE_POSITION),
        row_source(NEBULA_SOURCE_COORD, 1u, 3u, 0u, NEBULA_SOURCE_EYE_ON_BILLBOARD),
        row_source(NEBULA_SOURCE_REGISTER, 0u),
    };
    float rows[4][4];
    std::memcpy(rows[0], matrix[0], sizeof(rows[0]));
    std::memcpy(rows[1], matrix[1], sizeof(rows[1]));
    std::memcpy(rows[2], matrix[2], sizeof(rows[2]));
    const float plain[4] = {0.1f, 0.2f, 0.3f, 0.4f};
    std::memcpy(rows[3], plain, sizeof(rows[3]));
    turn_eye_rows(sources, 4u, view, rows);
    // The game's turn of a billboard's eye rows as it was: pOut a row of the matrix.
    const auto game = [&](const float* row, bool position, float* out) {
        std::memcpy(out, row, sizeof(float) * 4u);
        const float a0 = out[0], a1 = out[1], a2 = out[2];
        for (unsigned c = 0; c < 3u; ++c) {
            out[c] = a0 * view[0][c] + a1 * view[1][c] + a2 * view[2][c];
        }
        if (position) {
            out[3] += a0 * view[0][3] + a1 * view[1][3] + a2 * view[2][3];
        }
    };
    float expected[4];
    game(matrix[0], true, expected);
    check(std::memcmp(rows[0], expected, sizeof(expected)) == 0, "a position's row turns as the game turns it");
    game(matrix[1], true, expected);
    check(std::memcmp(rows[1], expected, sizeof(expected)) == 0, "each row of the matrix turns");
    game(matrix[2], false, expected);
    check(std::memcmp(rows[2], expected, sizeof(expected)) == 0 && rows[2][3] == 4.0f, "a direction takes no translation");
    check(std::memcmp(rows[3], plain, sizeof(plain)) == 0, "a row not marked stays");
    turn_eye_rows(nullptr, 4u, view, rows);  // a slot registered without CROW: nothing to turn
    // A coordinate the draw gives its own matrix stays as given (MaterialDraw::setCoordinate replaced the turned row).
    std::memcpy(rows[0], matrix[0], sizeof(rows[0]));
    std::memcpy(rows[2], matrix[2], sizeof(rows[2]));
    NebulaFrameSource given{};
    given.source = NEBULA_SOURCE_COORD;
    given.index = 0u;
    given.rows = 3u;
    turn_eye_rows(sources, 4u, view, rows, &given, 1u);
    check(std::memcmp(rows[0], matrix[0], sizeof(rows[0])) == 0, "a coordinate the draw gives is not turned");
    game(matrix[2], false, expected);
    check(std::memcmp(rows[2], expected, sizeof(expected)) == 0, "another coordinate still turns");
}

// R5.6: an anchored fog's range per picture is MR::calcFogStartEnd's (ModelUtil.cpp) for that picture's view: the game's
// rule as it reads, in its order of operations (NebulaMtxMultVec's depth), against resolve_fog_rows, to the bit.
void game_fog(const float (*view)[4], const float pos[3], float strength, float& start, float& end) {
    const float x = pos[0], y = pos[1], z = pos[2];
    const float rz = (view[2][0] * x + view[2][2] * z) + (view[2][1] * y + view[2][3]);
    const float depth = -rz;
    if (strength == 0.0f) {
        start = depth;
        end = 100000.0f;
        return;
    }
    start = 100.0f;
    end = 100.0f + ((depth - 100.0f) / strength);
    if (end > 100000.0f) {
        end = 100000.0f;
        start = depth - (100000.0f - depth) * (strength / (1.0f - strength));
    }
}

void fog_range_as_the_game() {
    const float view[3][4] = {{0.8f, 0.0f, -0.6f, 120.0f}, {0.0f, 1.0f, 0.0f, -35.5f}, {0.6f, 0.0f, 0.8f, -2400.25f}};
    const NebulaModelRowSource sources[3] = {row_source(NEBULA_SOURCE_FOG, 0u), row_source(NEBULA_SOURCE_FOG_COLOR, 0u),
                                             row_source(NEBULA_SOURCE_REGISTER, 1u)};
    // A near anchor, a far one whose end passes 100000 (the second branch), and strength 0.
    const float anchors[3][4] = {{310.0f, 12.0f, -95.0f, 0.35f}, {-4000.0f, 0.0f, -90000.0f, 0.97f}, {55.0f, 5.0f, 70.0f, 0.0f}};
    for (const auto& anchor : anchors) {
        float rows[3][4] = {{1.0f, 2.0f, 0.5f, 9000.0f}, {0.2f, 0.3f, 0.4f, 2.0f}, {7.0f, 7.0f, 7.0f, 7.0f}};
        resolve_fog_rows(sources, 3u, view, anchor, rows);
        float start = 0.0f, end = 0.0f;
        game_fog(view, anchor, anchor[3], start, end);
        check(rows[0][0] == start && rows[0][1] == end, "the fog row's start and end are the game's for the view");
        check(rows[0][2] == 0.5f && rows[0][3] == 9000.0f, "the fog row's near and far stay");
        check(rows[1][0] == 0.2f && rows[2][0] == 7.0f, "rows of other sources stay");
    }
    float moved[3][4] = {};
    const float other_view[3][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, -800.0f}};
    resolve_fog_rows(sources, 3u, other_view, anchors[0], moved);
    float start = 0.0f, end = 0.0f;
    game_fog(view, anchors[0], anchors[0][3], start, end);
    check(moved[0][1] != end, "another view gives the fog another range");
    // The anchor among a record's own sources.
    NebulaFrameSource own[2]{};
    own[0].source = NEBULA_SOURCE_FOG;
    own[0].rows = 1u;
    own[0].value = 0u;
    own[1].source = NEBULA_SOURCE_FOG_ANCHOR;
    own[1].rows = 1u;
    own[1].value = 1u;
    const float values[2][4] = {{1.0f, 2.0f, 3.0f, 4.0f}, {5.0f, 6.0f, 7.0f, 0.5f}};
    check(fog_anchor(own, 2u, values, 2u) == values[1], "the record's anchor is found among its sources");
    check(fog_anchor(own, 1u, values, 2u) == nullptr, "a record with no anchor has none");
    check(fog_anchor(own, 2u, values, 1u) == nullptr, "an anchor past the list's values is none");
}

}  // namespace

// Enhanced and Ray Traced sample the cook's made levels; Original keeps to the first (the console's draws). The disc held
// one level of such a picture, so the game's own sampler for it reads the first only: every sampler builder asks
// take_made_levels with the look, and a sampler table built in one look is stale in the other.
void made_levels_follow_the_look() {
    // The sampler the importer writes for the 6,713 model maps whose levels it made: linear, the first level only.
    const auto games = [](TexWrap s, TexWrap t) {
        TextureSampler mode;
        mode.wrap_s = s;
        mode.wrap_t = t;
        mode.min_linear = mode.mag_linear = true;
        mode.anisotropy = 1u;
        return mode;
    };
    const auto taken = [&](TextureSampler mode, bool generated, bool native) {
        take_made_levels(mode, generated, native);
        return mode;
    };
    const TextureSampler ground = games(TexWrap::Repeat, TexWrap::Repeat);
    for (const TextureSampler& tiling : {ground, games(TexWrap::Mirror, TexWrap::Repeat), games(TexWrap::Mirror, TexWrap::Mirror)}) {
        const TextureSampler read = taken(tiling, true, true);
        check(read.mip == 2u && read.min_lod == 0.0f && read.max_lod >= 16.0f,
              "Enhanced and Ray Traced read a tiling map's made levels, between levels");
        check(read.wrap_s == tiling.wrap_s && read.wrap_t == tiling.wrap_t && read.min_linear && read.mag_linear,
              "its wraps and filters stay the game's");
        check(taken(tiling, true, false) == tiling, "Original: the game's sampler, the first level only");
    }
    // Levels the game asked of a map that has only made ones: Original keeps to the first.
    TextureSampler asked = ground;
    asked.mip = 2u;
    asked.max_lod = 4.0f;
    check(taken(asked, true, false).max_lod == 0.0f, "Original: a record with made levels keeps to its first level");
    // Held at an edge (eyes, toon ramps, highlights, decals) or point-sampled: the first level in every look.
    for (const TextureSampler& held : {games(TexWrap::Clamp, TexWrap::Clamp), games(TexWrap::Repeat, TexWrap::Clamp),
                                       games(TexWrap::Clamp, TexWrap::Mirror)}) {
        check(taken(held, true, true) == held, "a map held at an edge stays on its first level");
    }
    TextureSampler point = ground;
    point.min_linear = false;
    check(taken(point, true, true) == point, "a point-sampled map stays on its first level");
    check(taken(ground, false, true) == ground && taken(ground, false, false) == ground,
          "levels the game authored are sampled as its sampler asks, in every look");
    // Original, Enhanced, Ray Traced (with and without the enhanced lighting under it is one), at two generations: all keys differ.
    const std::uint32_t keys[] = {sampler_generation_in(7u, false, false), sampler_generation_in(7u, true, false), sampler_generation_in(7u, true, true),
                                  sampler_generation_in(8u, false, false), sampler_generation_in(8u, true, false), sampler_generation_in(8u, true, true)};
    for (std::size_t a = 0; a < std::size(keys); ++a) {
        for (std::size_t b = 0; b < a; ++b) {
            check(keys[a] != keys[b], "a look change makes the sampler tables stale, and a generation change too");
        }
    }
#ifdef GALAXY_DRAW_WALKER_CPP
    const std::string text = draw_walker_text();
    check(!text.empty(), "draw_walker.cpp is read");
    const auto count_of = [&text](const char* what) {
        std::size_t count = 0, at = 0;
        while ((at = text.find(what, at)) != std::string::npos) {
            ++count;
            ++at;
        }
        return count;
    };
    // The walker's sampler builders: the tables a draw binds, and the list the draws and the tracer read.
    check(count_of("TextureSampler mode;") >= 2u &&
              count_of("take_made_levels(mode, handle.generated_mips, native_look);") == count_of("TextureSampler mode;"),
          "every sampler builder asks take_made_levels with the look");
    check(count_of("handle.generated_mips") == count_of("take_made_levels(mode, handle.generated_mips, native_look);"),
          "no sampler judges made levels by itself");
    check(count_of("sampler_generation_in(renderer_.sampler_generation(), native_look, traced)") == 2u,
          "both caches key their samplers by the look");
#endif
}

// The console's negative level bias (its sharpening for 480 lines) is the Original look's alone: Enhanced and Ray Traced
// take none below 0, so no map is read finer than the pixel's footprint and shimmers as the camera moves. Every sampler
// the walker builds, and the tracer's own reads (rt_glue.cpp rt_map_bias), take the game's bias through game_lod_bias.
void the_consoles_sharpening_is_the_originals_alone() {
    check(game_lod_bias(-1.5f, false, false) == -1.5f && game_lod_bias(0.75f, false, false) == 0.75f, "Original keeps the game's bias");
    check(game_lod_bias(-1.5f, true, false) == 0.0f && game_lod_bias(-0.01f, true, false) == 0.0f, "Enhanced and Ray Traced take none below 0");
    check(game_lod_bias(0.75f, true, false) == 0.75f && game_lod_bias(0.0f, true, false) == 0.0f, "a bias of 0 or more is the game's in every look");
    check(game_lod_bias(-1.3f, true, true) == -1.3f && game_lod_bias(-1.3f, false, true) == -1.3f, "levels that are the picture keep the game's bias in every look");
    // Which levels are: a sky's drawn by hand in every look, a lava's while nothing is traced, and no other map's (water's waves).
    struct Map {
        bool lod_arbitrary, authored_levels, lava;
    };
    for (unsigned n = 0; n < 32u; ++n) {
        const Map map{(n & 1u) != 0u, (n & 2u) != 0u, (n & 4u) != 0u};
        const bool sky = (n & 8u) != 0u, traced = (n & 16u) != 0u;
        const bool by_hand = map.lod_arbitrary || map.authored_levels;
        check(levels_are_the_picture(map, sky, traced) == (by_hand && (sky || (map.lava && !traced))), "a sky's and, untraced, a lava's hand-drawn levels are the picture");
    }
    constexpr Map lava{false, true, true}, waves{false, true, false}, rock{false, false, false};
    check(game_lod_bias(-1.3f, true, levels_are_the_picture(lava, false, false)) == -1.3f, "the Enhanced look reads a lava at the level the game showed");
    check(game_lod_bias(-1.3f, true, levels_are_the_picture(lava, false, true)) == 0.0f, "ray tracing's draws read it as they did");
    check(game_lod_bias(-1.0f, true, levels_are_the_picture(waves, false, false)) == 0.0f && game_lod_bias(-1.0f, true, levels_are_the_picture(rock, false, false)) == 0.0f,
          "water's waves and every other map keep the look they have");
#ifdef GALAXY_DRAW_WALKER_CPP
    const std::string text = draw_walker_text();
    check(!text.empty(), "draw_walker.cpp is read");
    const auto count_of = [&](const char* needle) {
        std::size_t n = 0;
        for (std::size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1u)) {
            ++n;
        }
        return n;
    };
    const std::size_t builders = count_of("TextureSampler mode;");
    check(builders >= 2u && count_of("mode.lod_bias = game_lod_bias(t.lod_bias, native_look, levels_are_the_picture(handle, sky_only, traced));") == builders &&
              count_of("mode.lod_bias =") == builders,
          "each of the walker's sampler builders takes the game's bias through game_lod_bias, none as it is");
    // Which draw asks is told before the samplers are (TextureTable::name), at both of the walk's binds.
    const char* const named = "registries_.table(item.textures).name(item);\n                walk_";
    check(count_of(named) == 2u && count_of("tables(item.textures,") == 2u, "each draw names itself to its table before it is walked");
#endif
}

// A draw on a part that is switched off: no hue but the steel's own, its brightness kept; its coordinates and its fog as they were; the
// half of it that is on again as the game has it.
void a_part_switched_off_has_no_colour() {
    const NebulaModelRowSource sources[5] = {{.source = NEBULA_SOURCE_REGISTER}, {.source = NEBULA_SOURCE_CONSTANT},
                                             {.source = NEBULA_SOURCE_MATERIAL_COLOR}, {.source = NEBULA_SOURCE_COORD}, {.source = NEBULA_SOURCE_FOG_COLOR}};
    const float gold[4] = {0.4f, 0.36f, 0.08f, 0.7f};
    float rows[5][4], half[5][4], on[5][4];
    for (auto* all : {rows, half, on}) {
        for (unsigned k = 0; k < 5u; ++k) {
            std::memcpy(all[k], gold, sizeof(gold));
        }
    }
    slate_rows(sources, 5u, 1.0f, rows);
    slate_rows(sources, 5u, 0.5f, half);
    slate_rows(sources, 5u, 0.0f, on);
    slate_rows(nullptr, 5u, 1.0f, on);
    const float grey = 0.2126f * gold[0] + 0.7152f * gold[1] + 0.0722f * gold[2];
    for (unsigned k = 0; k < 3u; ++k) {
        check(rows[k][2] > rows[k][1] && rows[k][1] > rows[k][0] && rows[k][2] < 1.3f * rows[k][0], "off: a cool grey");
        check(std::fabs(rows[k][1] - grey) < 1e-6f && rows[k][3] == gold[3], "off: as bright as it was, its alpha its own");
        check(std::fabs(half[k][0] - 0.5f * (gold[0] + rows[k][0])) < 1e-6f, "half on: half way back to its colour");
    }
    check(std::memcmp(rows[3], gold, sizeof(gold)) == 0 && std::memcmp(rows[4], gold, sizeof(gold)) == 0, "its coordinates and its fog stay");
    check(std::memcmp(on[0], gold, sizeof(gold)) == 0, "on: the game's colours, to the bit");
}

int main() {
    made_levels_follow_the_look();
    the_consoles_sharpening_is_the_originals_alone();
    block_equals_fill_and_edits();
    mix_equals_todays();
    versions_and_forgetting();
    eye_rows_turn_as_the_game();
    fog_range_as_the_game();
    a_part_switched_off_has_no_colour();
    if (failures != 0) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("material block: all checks passed\n");
    return 0;
}
