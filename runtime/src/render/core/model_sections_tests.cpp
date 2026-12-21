// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Tests of model 14's section table as the game and the host read it (nebula_model.h: nebula_model_section,
// nebula_model_view; FRAME-MODEL 2.8): every section found by name, a later field or an unknown optional section read
// past, and each fault named: another version, a missing section, an unknown required one, a section past the block's
// end or with entries shorter than the reader's, envelopes without one inverse bind a joint. The cook's opacity
// micromaps (RTOM: nebula_model_micromaps, nebula_model_micromap) read whole, and a hostile or truncated section refused:
// a record past the section, inside the records, off 256 bytes, of another stride or count, a micromap of another
// triangle count, a descriptor or index that is not its triangle's.
#include <nebula_model.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

constexpr std::uint32_t name(const char (&text)[5]) {
    return NEBULA_MODEL_SECTION(text[0], text[1], text[2], text[3]);
}

// A block as the cooker lays it out: the header's 112 bytes, each array, the scalars, the table at the end. Each
// section here holds `count` entries of its least stride.
struct Block {
    std::vector<std::uint8_t> bytes;
    std::vector<NebulaModelSection> table;

    void add(std::uint32_t section, std::uint32_t count, std::uint32_t stride, std::uint32_t flags = NEBULA_MODEL_SECTION_REQUIRED) {
        bytes.resize((bytes.size() + 7u) & ~std::size_t{7u});  // every place 8-aligned, as the least alignment asks
        const auto at = static_cast<std::uint32_t>(bytes.size());
        bytes.resize(bytes.size() + static_cast<std::size_t>(count) * stride);
        table.push_back({section, flags, at, count * stride, count, stride});
    }
    std::vector<std::uint8_t> finish() const {
        std::vector<std::uint8_t> out = bytes;
        const auto sections_at = static_cast<std::uint32_t>(out.size());
        out.resize(out.size() + table.size() * sizeof(NebulaModelSection));
        std::memcpy(out.data() + sections_at, table.data(), table.size() * sizeof(NebulaModelSection));
        NebulaModelHeader header{};
        header.magic = NEBULA_MODEL_MAGIC;
        header.version = NEBULA_MODEL_VERSION;
        header.size = static_cast<std::uint32_t>(out.size());
        header.section_count = static_cast<std::uint32_t>(table.size());
        header.sections_at = sections_at;
        std::memcpy(out.data(), &header, sizeof(header));
        return out;
    }
};

Block model(std::uint32_t joints, std::uint32_t envelopes, std::uint32_t binds) {
    Block b;
    b.bytes.resize(sizeof(NebulaModelHeader));
    b.add(name("JNTS"), joints, 96u);
    b.add(name("STEP"), 2u * joints, 8u);
    b.add(name("JMSH"), 1u, 4u);
    b.add(name("DMTX"), 1u, 8u);
    b.add(name("ENVL"), envelopes, 8u);
    b.add(name("MIXS"), 2u * envelopes, 8u);
    b.add(name("IBND"), binds, 48u);
    b.add(name("IMPT"), 1u, 4u);
    b.add(name("MESH"), 1u, 100u);
    b.add(name("MATL"), 1u, 64u);
    b.add(name("MSRC"), 1u, 252u);
    b.add(name("FORM"), 1u, 80u);
    b.add(name("SLOT"), 2u, 8u);
    b.add(name("COOR"), 1u, 8u);
    b.add(name("CMTX"), 0u, 104u);
    b.add(name("FTEX"), 2u, 1u);
    b.add(name("FINP"), 4u, 1u);
    b.add(name("TEXR"), 1u, 20u);
    b.add(name("NAME"), 16u, 1u);
    b.add(name("GEOM"), 64u, 1u);
    b.add(name("TIMG"), 0u, 1u);
    b.add(name("SAMP"), 1u, 20u);
    b.add(name("MODL"), 1u, 8u);
    const std::uint32_t scalars = b.table.back().at;
    const std::uint32_t values[2] = {5u, 77u};
    std::memcpy(b.bytes.data() + scalars, values, sizeof(values));
    // The forms' rows in final floats and their sources, three each (FRAME-MODEL 2.11).
    b.add(name("CBLK"), 3u, 16u);
    b.add(name("CROW"), 3u, 8u);
    return b;
}

NebulaModelCheck view_of(const std::vector<std::uint8_t>& bytes, NebulaModelView& view) {
    return nebula_model_view(bytes.data(), static_cast<std::uint32_t>(bytes.size()), &view);
}

void test_resolved() {
    const Block b = model(3u, 2u, 3u);
    const std::vector<std::uint8_t> bytes = b.finish();
    NebulaModelView view{};
    const NebulaModelCheck result = view_of(bytes, view);
    check(result.fault == NEBULA_MODEL_FINE, "a model of 14 reads");
    check(view.joint_count == 3u && view.joints_at == b.table[0].at, "the joints by JNTS");
    check(view.step_count == 6u && view.envelope_count == 2u && view.mix_count == 4u, "the counts by their sections");
    check(view.inverse_bind_count == 3u && view.inverse_binds_at == b.table[6].at, "the inverse binds by IBND's count");
    check(view.mesh_count == 1u && view.material_count == 1u && view.texture_count == 1u && view.sampler_count == 1u, "meshes, materials, textures");
    check(view.geometry_size == 64u && view.geometry_at == b.table[19].at, "the geometry by GEOM's span");
    check(view.names_size == 16u && view.images_size == 0u, "the names and the images by their spans");
    check(view.full_weight_count == 5u && view.source_vertex_count == 77u, "the scalars from MODL");
    const auto* header = reinterpret_cast<const NebulaModelHeader*>(bytes.data());
    const NebulaModelSection* geometry = nebula_model_section(header, name("GEOM"));
    check(geometry != nullptr && geometry->at == b.table[19].at && geometry->size == 64u, "nebula_model_section finds GEOM");
    check(nebula_model_section(header, name("LGHT")) == nullptr, "a section the file does not have is null");
    check(view.form_count == 1u && view.slot_count == 2u && view.maps_size == 2u &&
              view.inputs_size == 4u && view.msrc_count == 1u && view.msrc_stride == 252u && view.coord_count == 1u && view.coord_matrix_count == 0u,
          "the material sections by their counts");
    check(view.block_count == 3u && view.blocks_at == b.table[23].at && view.source_count == 3u && view.source_stride == 8u,
          "CBLK and CROW by their counts, one each a form's row");
}

void test_read_past() {
    // A later field (a longer stride) and an optional section this reader does not know are read past.
    Block b = model(1u, 0u, 0u);
    b.table[0].stride = 100u;
    b.table[0].size = 100u;
    b.add(name("SAMP"), 2u, 32u, 0u);
    NebulaModelView view{};
    check(view_of(b.finish(), view).fault == NEBULA_MODEL_FINE && view.joint_count == 1u && view.joint_stride == 100u,
          "a longer entry and an unknown optional section are read past");
    // A reader steps by the written stride: the second mesh's first field where a 104-byte stride puts it.
    Block m = model(1u, 0u, 0u);
    m.table.erase(m.table.begin() + 8);
    m.add(name("MESH"), 2u, 104u);
    const float second = 7.5f;
    std::memcpy(m.bytes.data() + m.table.back().at + 104u, &second, 4u);
    const std::vector<std::uint8_t> bytes = m.finish();
    NebulaModelView mesh_view{};
    check(view_of(bytes, mesh_view).fault == NEBULA_MODEL_FINE && mesh_view.mesh_stride == 104u && mesh_view.mesh_count == 2u,
          "a mesh section of a longer stride reads");
    const auto* mesh = static_cast<const NebulaModelMesh*>(nebula_model_entry(bytes.data(), mesh_view.meshes_at, mesh_view.mesh_stride, 1u));
    check(mesh->min[0] == 7.5f, "the second entry by the written stride");
}

void test_faults() {
    char text[5];
    {
        std::vector<std::uint8_t> bytes = model(1u, 0u, 0u).finish();
        const std::uint32_t twelve = 12u;
        std::memcpy(bytes.data() + 4, &twelve, 4u);
        NebulaModelView view{};
        const NebulaModelCheck result = view_of(bytes, view);
        check(result.fault == NEBULA_MODEL_OTHER_VERSION && result.what == 12u, "a model of 12 names its version");
    }
    {
        Block b = model(1u, 0u, 0u);
        b.table.erase(b.table.begin() + 9);  // MATL
        NebulaModelView view{};
        const NebulaModelCheck result = view_of(b.finish(), view);
        nebula_model_section_text(result.what, text);
        check(result.fault == NEBULA_MODEL_MISSING_SECTION && std::strcmp(text, "MATL") == 0, "a model without MATL is refused, naming it");
    }
    {
        Block b = model(1u, 0u, 0u);
        b.add(name("LGHT"), 1u, 16u);
        NebulaModelView view{};
        const NebulaModelCheck result = view_of(b.finish(), view);
        nebula_model_section_text(result.what, text);
        check(result.fault == NEBULA_MODEL_UNKNOWN_REQUIRED && std::strcmp(text, "LGHT") == 0,
              "a required section this reader does not know is named");
    }
    {
        Block b = model(1u, 0u, 0u);
        b.table[8].stride = 96u;  // MESH entries shorter than the reader's 100
        b.table[8].size = 96u;
        NebulaModelView view{};
        const NebulaModelCheck result = view_of(b.finish(), view);
        nebula_model_section_text(result.what, text);
        check(result.fault == NEBULA_MODEL_BAD_SECTION && std::strcmp(text, "MESH") == 0, "short entries are named");
    }
    {
        Block b = model(1u, 0u, 0u);
        b.table[19].size = 1u << 20u;  // GEOM past the end
        NebulaModelView view{};
        const NebulaModelCheck result = view_of(b.finish(), view);
        nebula_model_section_text(result.what, text);
        check(result.fault == NEBULA_MODEL_BAD_SECTION && std::strcmp(text, "GEOM") == 0, "a section past the end is named");
    }
    {
        NebulaModelView view{};
        const NebulaModelCheck result = view_of(model(4u, 2u, 0u).finish(), view);
        nebula_model_section_text(result.what, text);
        check(result.fault == NEBULA_MODEL_BAD_SECTION && std::strcmp(text, "IBND") == 0,
              "envelopes without one inverse bind a joint are refused");
    }
    {
        std::vector<std::uint8_t> bytes = model(1u, 0u, 0u).finish();
        NebulaModelView view{};
        check(nebula_model_view(bytes.data(), 64u, &view).fault == NEBULA_MODEL_NOT_A_MODEL, "a block shorter than its header");
        bytes[0] ^= 1u;
        check(view_of(bytes, view).fault == NEBULA_MODEL_NOT_A_MODEL, "no magic, no model");
    }
    // A material's, a form's or an MSRC entry's range outside its section (FRAME-MODEL 2.9).
    const auto range_fault = [&text](std::uint32_t section, std::uint32_t offset, std::uint32_t value, const char* named) {
        Block b = model(1u, 0u, 0u);
        std::memcpy(b.bytes.data() + b.table[section].at + offset, &value, 4u);
        NebulaModelView view{};
        const NebulaModelCheck result = view_of(b.finish(), view);
        nebula_model_section_text(result.what, text);
        return result.fault == NEBULA_MODEL_BAD_RANGE && std::strcmp(text, named) == 0;
    };
    check(range_fault(9u, 32u, 1u, "MSRC"), "a material naming an MSRC entry past the section");
    {
        Block b = model(1u, 0u, 0u);
        b.table[2].stride = 8u;  // JMSH: a list of mesh numbers, not a record
        b.table[2].count = 1u;
        NebulaModelView view{};
        const NebulaModelCheck result = view_of(b.finish(), view);
        nebula_model_section_text(result.what, text);
        check(result.fault == NEBULA_MODEL_BAD_SECTION && std::strcmp(text, "JMSH") == 0, "a list's entries are its stride exactly");
    }
    {
        Block b = model(1u, 0u, 0u);
        b.table[11].stride = 84u;  // FORM holds u64 hashes: 8-aligned entries
        b.table[11].size = 84u;
        b.bytes.resize(b.bytes.size() + 4u);
        NebulaModelView view{};
        const NebulaModelCheck result = view_of(b.finish(), view);
        nebula_model_section_text(result.what, text);
        check(result.fault == NEBULA_MODEL_BAD_SECTION && std::strcmp(text, "FORM") == 0, "a misaligned stride is refused");
    }
    {
        Block b = model(1u, 0u, 0u);
        b.table[11].stride = 64u;  // a FORM written before the program's description (R3.9): shorter than this reader's
        b.table[11].size = 64u;
        NebulaModelView view{};
        const NebulaModelCheck result = view_of(b.finish(), view);
        nebula_model_section_text(result.what, text);
        check(result.fault == NEBULA_MODEL_BAD_SECTION && std::strcmp(text, "FORM") == 0, "a form without its description is refused");
    }
    check(range_fault(9u, 36u, 1u, "SLOT") == false, "a material's slots inside SLOT");
    check(range_fault(9u, 36u, 5u, "SLOT"), "a material's slots past SLOT");
    check(range_fault(9u, 44u, 1u, "FORM") == false && range_fault(9u, 44u, 2u, "FORM"), "a material's forms past FORM");
    check(range_fault(10u, 232u, 1u, "COOR") == false && range_fault(10u, 232u, 2u, "COOR"), "an MSRC entry's coordinates past COOR");
    check(range_fault(10u, 240u, 1u, "CMTX") && range_fault(10u, 240u, 0u, "CMTX") == false, "an MSRC entry's matrices past CMTX");
    check(range_fault(11u, 16u, 1u, "MATL"), "a form of a material the model does not have");
    check(range_fault(11u, 20u, 4u, "CBLK"), "a form's rows past CBLK");
    check(range_fault(11u, 44u, 5u, "FINP"), "a form's inputs past FINP");
    check(range_fault(17u, 16u, 1u, "SAMP"), "a texture naming a sampler past SAMP");
    // CBLK and CROW: one entry each for every row of every form; CBLK a list of four floats, CROW a record that may gain fields.
    const auto table_fault = [&text](std::uint32_t entry, std::uint32_t count, std::uint32_t stride, const char* named, std::uint32_t fault) {
        Block b = model(1u, 0u, 0u);
        b.table[entry].count = count;
        b.table[entry].stride = stride;
        b.table[entry].size = count * stride;
        b.bytes.resize(b.bytes.size() + count * stride);
        NebulaModelView view{};
        const NebulaModelCheck result = view_of(b.finish(), view);
        nebula_model_section_text(result.what, text);
        return result.fault == fault && (fault == NEBULA_MODEL_FINE || std::strcmp(text, named) == 0);
    };
    check(table_fault(23u, 2u, 16u, "CROW", NEBULA_MODEL_BAD_RANGE), "CROW with more entries than CBLK");
    check(table_fault(24u, 4u, 8u, "CROW", NEBULA_MODEL_BAD_RANGE), "CROW with fewer entries than CBLK");
    check(table_fault(23u, 3u, 20u, "CBLK", NEBULA_MODEL_BAD_SECTION), "CBLK's entries are four floats exactly");
    check(table_fault(24u, 3u, 12u, "CROW", NEBULA_MODEL_FINE), "a longer CROW entry is read past");
}

}  // namespace

// One micromap as omm_bake.rs micromap_bytes lays it out for `triangles` triangles: 64 bytes of states each, the
// descriptors on the next multiple of 256, the indices on the next, nothing after.
struct Micromap {
    std::vector<std::uint8_t> bytes;
    std::uint32_t triangles_at = 0u, indices_at = 0u;
};

void put32(std::vector<std::uint8_t>& bytes, std::size_t at, std::uint32_t value) {
    std::memcpy(bytes.data() + at, &value, 4u);
}

std::uint32_t round256(std::uint32_t bytes) { return (bytes + 255u) / 256u * 256u; }

Micromap micromap(std::uint32_t triangles) {
    Micromap m;
    m.triangles_at = round256(triangles * NEBULA_MODEL_RTOM_STATE_BYTES);
    m.indices_at = round256(m.triangles_at + 8u * triangles);
    m.bytes.assign(m.indices_at + 4u * triangles, 0u);
    for (std::uint32_t t = 0; t < triangles; ++t) {
        m.bytes[t * NEBULA_MODEL_RTOM_STATE_BYTES] = static_cast<std::uint8_t>(0x55u + t);  // some states
        put32(m.bytes, m.triangles_at + t * 8u, t * NEBULA_MODEL_RTOM_STATE_BYTES);
        put32(m.bytes, m.triangles_at + t * 8u + 4u, NEBULA_MODEL_RTOM_LEVEL | NEBULA_MODEL_RTOM_FORMAT << 16u);
        put32(m.bytes, m.indices_at + t * 4u, t);
    }
    return m;
}

// A section as omm_bake.rs rtom_section writes it, for one mesh: the record (plain, then refined) padded to 256, then the
// plain micromap of `plain` triangles and the refined one of `refined` (0: none).
std::vector<std::uint8_t> rtom_section(std::uint32_t plain, std::uint32_t refined) {
    std::vector<std::uint8_t> out(256u, 0u);
    const auto place = [&out](std::uint32_t triangles, std::size_t record) {
        if (triangles == 0u) {
            return;
        }
        const Micromap m = micromap(triangles);
        const auto at = round256(static_cast<std::uint32_t>(out.size()));
        out.resize(at, 0u);
        out.insert(out.end(), m.bytes.begin(), m.bytes.end());
        put32(out, record, at);
        put32(out, record + 4u, static_cast<std::uint32_t>(m.bytes.size()));
        put32(out, record + 8u, m.triangles_at);
        put32(out, record + 12u, m.indices_at);
    };
    place(plain, 0u);
    place(refined, 16u);
    return out;
}

// The test model with an RTOM section of `section`'s bytes (stride and count as given), 4-aligned as the cook places it.
std::vector<std::uint8_t> with_rtom(const std::vector<std::uint8_t>& section, std::uint32_t count = 1u,
                                    std::uint32_t stride = NEBULA_MODEL_RTOM_RECORD, std::uint32_t size_change = 0u) {
    Block b = model(1u, 0u, 0u);
    b.bytes.resize(b.bytes.size() + 4u);  // on 4 bytes, not 8 or 256: the reader copies the section
    const auto at = static_cast<std::uint32_t>(b.bytes.size());
    b.bytes.insert(b.bytes.end(), section.begin(), section.end());
    b.table.push_back({name("RTOM"), 0u, at, static_cast<std::uint32_t>(section.size()) - size_change, count, stride});
    return b.finish();
}

NebulaModelMicromapsCheck rtom_of(const std::vector<std::uint8_t>& bytes, NebulaModelMicromaps& maps) {
    NebulaModelView view{};
    if (view_of(bytes, view).fault != NEBULA_MODEL_FINE) {
        return NEBULA_MODEL_RTOM_BAD;
    }
    return nebula_model_micromaps(reinterpret_cast<const NebulaModelHeader*>(bytes.data()), static_cast<std::uint32_t>(bytes.size()),
                                  view.mesh_count, &maps);
}

void test_micromaps() {
    // A whole section reads, each record's micromap at its place for its own triangle count.
    {
        const std::vector<std::uint8_t> bytes = with_rtom(rtom_section(3u, 7u));
        NebulaModelMicromaps maps{};
        check(rtom_of(bytes, maps) == NEBULA_MODEL_RTOM_FINE && maps.mesh_count == 1u && maps.bytes != nullptr,
              "a model's RTOM section reads");
        NebulaModelMicromap plain{}, refined{};
        check(nebula_model_micromap(&maps, 0u, 0, 3u, &plain) == NEBULA_MODEL_RTOM_FINE && plain.at == 256u &&
                  plain.triangles_at == 256u && plain.indices_at == 512u && plain.size == 512u + 12u,
              "the plain triangles' micromap, laid out as the cook lays it");
        check(nebula_model_micromap(&maps, 0u, 1, 7u, &refined) == NEBULA_MODEL_RTOM_FINE && refined.at % 256u == 0u &&
                  refined.at >= plain.at + plain.size && maps.bytes[refined.at] == 0x55u,
              "the refined triangles' micromap after it, its first states where the record says");
        NebulaModelMicromap other{};
        check(nebula_model_micromap(&maps, 0u, 0, 4u, &other) == NEBULA_MODEL_RTOM_BAD &&
                  nebula_model_micromap(&maps, 0u, 1, 3u, &other) == NEBULA_MODEL_RTOM_BAD,
              "a micromap is never taken for another triangle count");
        check(nebula_model_micromap(&maps, 1u, 0, 3u, &other) == NEBULA_MODEL_RTOM_NONE, "a mesh past the section has none");
    }
    // No section, and a record of no micromap: none, not a fault.
    {
        NebulaModelMicromaps maps{};
        check(rtom_of(model(1u, 0u, 0u).finish(), maps) == NEBULA_MODEL_RTOM_NONE && maps.bytes == nullptr, "no RTOM: none");
        const std::vector<std::uint8_t> bytes = with_rtom(rtom_section(3u, 0u));
        NebulaModelMicromap refined{};
        check(rtom_of(bytes, maps) == NEBULA_MODEL_RTOM_FINE && nebula_model_micromap(&maps, 0u, 1, 3u, &refined) == NEBULA_MODEL_RTOM_NONE,
              "a record of size 0 names none");
    }
    // Hostile and truncated sections are refused whole.
    {
        const std::vector<std::uint8_t> good = rtom_section(3u, 7u);
        NebulaModelMicromaps maps{};
        check(rtom_of(with_rtom(good, 1u, NEBULA_MODEL_RTOM_RECORD, 64u), maps) == NEBULA_MODEL_RTOM_BAD && maps.bytes == nullptr,
              "a truncated section (its last micromap past its end) is refused");
        check(rtom_of(with_rtom(good, 1u, 48u), maps) == NEBULA_MODEL_RTOM_BAD, "a record of another stride is refused");
        check(rtom_of(with_rtom(good, 2u), maps) == NEBULA_MODEL_RTOM_BAD, "a record count other than the meshes' is refused");
        std::vector<std::uint8_t> past = good;
        put32(past, 16u, 0xFFFFFF00u);  // the refined micromap's place: past the section, its end past 2^32
        check(rtom_of(with_rtom(past), maps) == NEBULA_MODEL_RTOM_BAD, "a record pointing past the section (and past 2^32) is refused");
        std::vector<std::uint8_t> big = good;
        put32(big, 4u, 0xFFFFFFF0u);  // the plain micromap's size
        check(rtom_of(with_rtom(big), maps) == NEBULA_MODEL_RTOM_BAD, "a size past the section is refused");
        std::vector<std::uint8_t> inside = good;
        put32(inside, 0u, 0u);  // over the records themselves
        check(rtom_of(with_rtom(inside), maps) == NEBULA_MODEL_RTOM_BAD, "a micromap over the records is refused");
        std::vector<std::uint8_t> off = good;
        put32(off, 0u, 260u);
        check(rtom_of(with_rtom(off), maps) == NEBULA_MODEL_RTOM_BAD, "a micromap off 256 bytes is refused");
        // The section's own place past the block: refused (the view itself refuses it first).
        std::vector<std::uint8_t> bytes = with_rtom(good);
        auto* header = reinterpret_cast<NebulaModelHeader*>(bytes.data());
        auto* table = reinterpret_cast<NebulaModelSection*>(bytes.data() + header->sections_at);
        table[header->section_count - 1u].size += 4096u;
        check(nebula_model_micromaps(header, static_cast<std::uint32_t>(bytes.size()), 1u, &maps) == NEBULA_MODEL_RTOM_BAD,
              "a section past the block is refused");
        check(nebula_model_micromaps(header, static_cast<std::uint32_t>(bytes.size()) - 8u, 1u, &maps) == NEBULA_MODEL_RTOM_BAD,
              "a block shorter than its header says is refused");
    }
    // A section that holds together with a micromap that does not: that micromap refused when used.
    {
        const auto bad_micromap = [](std::size_t at_in_micromap, std::uint32_t value, const char* what) {
            std::vector<std::uint8_t> section = rtom_section(3u, 0u);
            put32(section, 256u + at_in_micromap, value);
            const std::vector<std::uint8_t> bytes = with_rtom(section);
            NebulaModelMicromaps maps{};
            NebulaModelMicromap m{};
            check(rtom_of(bytes, maps) == NEBULA_MODEL_RTOM_FINE && nebula_model_micromap(&maps, 0u, 0, 3u, &m) == NEBULA_MODEL_RTOM_BAD, what);
        };
        bad_micromap(256u + 8u, 0u, "a descriptor naming another triangle's states is refused");
        bad_micromap(256u + 12u, 3u | NEBULA_MODEL_RTOM_FORMAT << 16u, "a descriptor of another level is refused");
        bad_micromap(256u + 4u, NEBULA_MODEL_RTOM_LEVEL | 1u << 16u, "a descriptor of two states is refused");
        bad_micromap(512u + 8u, 1u, "an index naming another triangle is refused");
    }
}

// A per-vertex stream section as the cook writes SKN4, TANG and BNRM (nebula-import model.rs): a record (first, count) a
// mesh, then the items, the mesh's at the records' end plus first * item.
std::vector<std::uint8_t> with_stream(const char (&tag)[5], std::uint32_t item, std::uint32_t first, std::uint32_t count, std::uint32_t items,
                                      std::uint32_t stride = NEBULA_MODEL_STREAM_RECORD, std::uint32_t records = 1u) {
    std::vector<std::uint8_t> section(std::size_t{records} * NEBULA_MODEL_STREAM_RECORD + std::size_t{items} * item, 0x5Au);
    put32(section, 0u, first);
    put32(section, 4u, count);
    Block b = model(1u, 0u, 0u);
    b.bytes.resize(b.bytes.size() + 4u);
    const auto at = static_cast<std::uint32_t>(b.bytes.size());
    b.bytes.insert(b.bytes.end(), section.begin(), section.end());
    b.table.push_back({name(tag), 0u, at, static_cast<std::uint32_t>(section.size()), records, stride});
    return b.finish();
}

NebulaModelMicromapsCheck stream_of(const std::vector<std::uint8_t>& bytes, const char (&tag)[5], std::uint32_t item, NebulaModelMeshStream& out,
                                    std::uint32_t mesh = 0u) {
    return nebula_model_mesh_stream(reinterpret_cast<const NebulaModelHeader*>(bytes.data()), static_cast<std::uint32_t>(bytes.size()), name(tag), 1u,
                                    item, mesh, &out);
}

// 2.4: the pose pass's streams (SKN4 four joints and weights, TANG, BNRM) read whole for the mesh's vertices, and a
// hostile or truncated section refused, never read past.
void test_pose_streams() {
    NebulaModelMeshStream out{};
    {
        const std::vector<std::uint8_t> bytes = with_stream("SKN4", NEBULA_MODEL_SKN4_ITEM, 2u, 5u, 7u);
        const NebulaModelSection* section = nebula_model_section(reinterpret_cast<const NebulaModelHeader*>(bytes.data()), name("SKN4"));
        check(section != nullptr && stream_of(bytes, "SKN4", NEBULA_MODEL_SKN4_ITEM, out) == NEBULA_MODEL_RTOM_FINE && out.count == 5u &&
                  out.bytes == bytes.data() + section->at + NEBULA_MODEL_STREAM_RECORD + 2u * 16u,
              "a mesh's SKN4 items read at the records' end plus its first");
        check(stream_of(bytes, "TANG", NEBULA_MODEL_TANG_ITEM, out) == NEBULA_MODEL_RTOM_NONE && out.bytes == nullptr, "no TANG section: none");
        check(stream_of(bytes, "SKN4", NEBULA_MODEL_SKN4_ITEM, out, 1u) == NEBULA_MODEL_RTOM_BAD, "a mesh past the records is refused");
    }
    check(stream_of(with_stream("TANG", NEBULA_MODEL_TANG_ITEM, 0u, 0u, 0u), "TANG", NEBULA_MODEL_TANG_ITEM, out) == NEBULA_MODEL_RTOM_NONE,
          "a record of no vertices: none, not a fault");
    check(stream_of(with_stream("SKN4", NEBULA_MODEL_SKN4_ITEM, 0u, 8u, 7u), "SKN4", NEBULA_MODEL_SKN4_ITEM, out) == NEBULA_MODEL_RTOM_BAD &&
              out.bytes == nullptr,
          "a truncated SKN4 (its mesh's last vertex past the section) is refused");
    check(stream_of(with_stream("SKN4", NEBULA_MODEL_SKN4_ITEM, 0xFFFFFFF0u, 4u, 7u), "SKN4", NEBULA_MODEL_SKN4_ITEM, out) == NEBULA_MODEL_RTOM_BAD,
          "a first past 2^32 bytes is refused");
    check(stream_of(with_stream("SKN4", NEBULA_MODEL_SKN4_ITEM, 0u, 4u, 7u, 12u), "SKN4", NEBULA_MODEL_SKN4_ITEM, out) == NEBULA_MODEL_RTOM_BAD,
          "a record of another stride is refused");
    check(stream_of(with_stream("SKN4", NEBULA_MODEL_SKN4_ITEM, 0u, 4u, 7u, NEBULA_MODEL_STREAM_RECORD, 2u), "SKN4", NEBULA_MODEL_SKN4_ITEM, out) ==
              NEBULA_MODEL_RTOM_BAD,
          "a record count other than the meshes' is refused");
    {
        std::vector<std::uint8_t> bytes = with_stream("BNRM", NEBULA_MODEL_BNRM_ITEM, 0u, 3u, 3u);
        auto* header = reinterpret_cast<NebulaModelHeader*>(bytes.data());
        auto* table = reinterpret_cast<NebulaModelSection*>(bytes.data() + header->sections_at);
        table[header->section_count - 1u].size += 4096u;
        check(nebula_model_mesh_stream(header, static_cast<std::uint32_t>(bytes.size()), name("BNRM"), 1u, NEBULA_MODEL_BNRM_ITEM, 0u, &out) ==
                  NEBULA_MODEL_RTOM_BAD,
              "a section past the block is refused");
    }
}

int main() {
    static_assert(sizeof(NebulaModelHeader) == 112u, "the header keeps 12's room");
    static_assert(sizeof(NebulaModelSection) == 24u, "a section is six words");
    test_resolved();
    test_read_past();
    test_faults();
    test_micromaps();
    test_pose_streams();
    if (failures != 0) {
        std::printf("%d failed\n", failures);
        return 1;
    }
    std::printf("model sections: all passed\n");
    return 0;
}
