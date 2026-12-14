// SPDX-License-Identifier: GPL-3.0-only
// The fonts of the game's text found by language: every one of the 14 languages' columns has its set and its region, and
// the parts come from a store at fonts/nebula-fonts.pak beside the program.
#include "galaxy/ui/text_fonts.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

namespace {

int failures = 0;

void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAILED: " << what << '\n';
        ++failures;
    }
}

// A store of files in one folder, as crates/nebula-import cook/store.rs writes one: a header, the files, then the nodes, the
// paths' hashes and the names.
std::vector<std::uint8_t> store_of(const std::vector<std::pair<std::string, std::string>>& files) {
    std::vector<std::uint8_t> out(64, 0);
    const auto put = [&out](const void* data, std::size_t size) {
        const auto* const bytes = static_cast<const std::uint8_t*>(data);
        out.insert(out.end(), bytes, bytes + size);
    };
    const auto hash_of = [](std::string_view path) {  // FNV-1a over the path in small letters
        std::uint64_t hash = 0xcbf29ce484222325ull;
        for (const char c : path) {
            hash ^= static_cast<std::uint8_t>(c >= 'A' && c <= 'Z' ? c + 32 : c);
            hash *= 0x100000001b3ull;
        }
        return hash;
    };
    struct Node {
        std::uint64_t position, size;
        std::uint32_t name, parent, flags, first, children, reserved;
    };
    struct Hash {
        std::uint64_t hash;
        std::uint32_t node, reserved;
    };
    const auto count = static_cast<std::uint32_t>(files.size());
    std::string names("\0NebulaText\0", 12);
    std::vector<Node> nodes{{64, 0, 0, 0, 1, 1, 1, 0}, {64, 0, 1, 0, 1, 2, count, 0}};
    std::vector<Hash> hashes{{hash_of(""), 0, 0}, {hash_of("nebulatext"), 1, 0}};
    for (std::uint32_t i = 0; i < count; ++i) {
        out.resize((out.size() + 31u) & ~std::size_t{31}, 0);
        nodes.push_back({out.size(), files[i].second.size(), static_cast<std::uint32_t>(names.size()), 1, 0, 0, 0, 0});
        hashes.push_back({hash_of("nebulatext/" + files[i].first), i + 2u, 0});
        put(files[i].second.data(), files[i].second.size());
        names += files[i].first;
        names.push_back('\0');
    }
    out.resize((out.size() + 31u) & ~std::size_t{31}, 0);
    std::sort(hashes.begin(), hashes.end(), [](const Hash& a, const Hash& b) { return a.hash < b.hash; });
    const std::uint64_t nodes_at = out.size();
    put(nodes.data(), nodes.size() * sizeof(Node));
    const std::uint64_t hashes_at = out.size();
    put(hashes.data(), hashes.size() * sizeof(Hash));
    const std::uint64_t names_at = out.size();
    put(names.data(), names.size());
    const std::uint64_t names_size = names.size();
    std::memcpy(out.data(), galaxy::assets::kStoreMagic, 8);
    const std::uint32_t version = galaxy::assets::kStoreVersion, total = count + 2u;
    std::memcpy(out.data() + 8, &version, 4);
    std::memcpy(out.data() + 12, &total, 4);
    std::memcpy(out.data() + 16, &nodes_at, 8);
    std::memcpy(out.data() + 24, &hashes_at, 8);
    std::memcpy(out.data() + 32, &names_at, 8);
    std::memcpy(out.data() + 40, &names_size, 8);
    std::memcpy(out.data() + 48, "NEBULA", 6);
    return out;
}

}  // namespace

int main() {
    using galaxy::ui::TextFonts;
    using galaxy::ui::text_font_set;
    using galaxy::ui::text_fonts_file;
    namespace fs = std::filesystem;
    for (const char* const column : {"UsEnglish", "EuEnglish", "UsFrench", "EuFrench", "UsSpanish", "EuSpanish", "EuGerman", "EuItalian",
                                     "EuDutch", "UsPortuguese", "EuPolish"}) {
        expect(text_font_set(column).set == "latin" && text_font_set(column).region == "jp", std::string(column) + " takes the latin set");
    }
    expect(text_font_set("JpJapanese").set == "jp" && text_font_set("KrKorean").set == "kr" && text_font_set("CnSimpChinese").set == "cn" &&
               text_font_set("TwTradChinese").set == "tw" && text_font_set("TwTradChinese").region == "tw" &&
               text_font_set("KrKorean").region == "kr",
           "each language of its own script takes its own set and region");

    const fs::path package = fs::temp_directory_path() / "galaxy-text-fonts-test";
    std::error_code error;
    fs::remove_all(package, error);
    fs::create_directories(package / "fonts", error);
    std::uint64_t size = 9;
    {
        TextFonts none;
        expect(!none.open(text_fonts_file({}, package)) && none.part("UsEnglish", TextFonts::Part::Set, size) == nullptr && size == 0u, "no fonts beside the program: no part");
        expect(!none.open(text_fonts_file({}, {})), "no package folder: no fonts");
        expect(text_fonts_file("a.pak", package) == "a.pak", "--text-fonts names another file");
    }
    {
        const std::vector<std::uint8_t> pak = store_of({{"latin.nfnt", "the latin set"}, {"latin.kern", "pairs"}, {"jp-wide.nfnt", "the rest"}, {"kr.nfnt", "korean"}});
        std::ofstream(package / "fonts" / "nebula-fonts.pak", std::ios::binary).write(reinterpret_cast<const char*>(pak.data()), static_cast<std::streamsize>(pak.size()));
        TextFonts fonts;
        expect(fonts.open(text_fonts_file({}, package)), "the fonts beside the program open");
        const auto said = [&](std::string_view column, TextFonts::Part part) {
            std::uint64_t bytes = 0;
            const void* const data = fonts.part(column, part, bytes);
            return data == nullptr ? std::string("-") : std::string(static_cast<const char*>(data), static_cast<std::size_t>(bytes));
        };
        expect(said("EuDutch", TextFonts::Part::Set) == "the latin set", "a set: " + said("EuDutch", TextFonts::Part::Set));
        expect(said("EuDutch", TextFonts::Part::Wide) == "the rest", "its region's other characters");
        expect(said("EuDutch", TextFonts::Part::Kerning) == "pairs", "its kerning");
        expect(said("KrKorean", TextFonts::Part::Set) == "korean" && said("KrKorean", TextFonts::Part::Wide) == "-", "a part the fonts lack is none");
    }
    fs::remove_all(package, error);
    if (failures == 0) std::cout << "text fonts: all passed\n";
    return failures == 0 ? 0 : 1;
}
