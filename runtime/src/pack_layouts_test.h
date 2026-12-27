// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The layouts of the mods and texture packs players have (runtime/tests/pack-layouts.tsv), put into a folder as an archive
// unpacks them. Tests only.

#include "galaxy/dolphin_pack.h"
#include "galaxy/texture_categories.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace galaxy::tests {

struct PackLayout {
    struct File {
        std::string path;
        std::vector<std::string> textures;  // the game's, which the picture is for
        bool disc = false;
    };
    std::string mod;
    std::vector<File> files;
    std::set<std::string> textures;  // all its pictures', each once
    bool disc = false;               // it has files for the disc

    // The one folder everything of the archive lies in, or nothing.
    [[nodiscard]] std::string top() const {
        const std::string first = files.front().path.substr(0, files.front().path.find('/') + 1u);
        const bool one = !first.empty() && std::all_of(files.begin(), files.end(), [&first](const File& file) { return file.path.starts_with(first); });
        return one ? first : std::string{};
    }

    // Its files under `to`, without the first `strip` letters of their paths.
    void put(const std::filesystem::path& to, std::size_t strip = 0u) const {
        for (const File& file : files) {
            const std::filesystem::path at = to / std::filesystem::path(file.path.substr(strip));
            std::filesystem::create_directories(at.parent_path());
            std::ofstream(at, std::ios::binary) << text_of(file);
        }
    }

private:
    // A Riivolution file names the folder of the mod's disc files; everything else is only there.
    [[nodiscard]] std::string text_of(const File& file) const {
        const std::string extension = lower(std::filesystem::path(file.path).extension().string());
        if (extension != ".xml") return file.path;
        if (lower(file.path).find("/config/") != std::string::npos) return R"(<riivolution version="2"/>)";
        const std::size_t at = lower(file.path).rfind("riivolution/");
        const std::string root = at == std::string::npos ? file.path.substr(0, file.path.rfind('/') + 1u) : file.path.substr(0, at);
        std::string folder;
        for (const File& other : files) {
            const std::size_t slash = other.path.find('/', root.size());
            if (other.disc && other.path.starts_with(root) && slash != std::string::npos && lower(other.path.substr(root.size())).rfind("riivolution/", 0) != 0u) {
                folder = other.path.substr(root.size(), slash - root.size());
                break;
            }
        }
        return R"(<wiidisc version="1"><id game="RMG"/><options><section name="S"><option name="O" default="1"><choice name="On">)"
               R"(<patch id="p"/></choice></option></section></options><patch id="p"><folder external="/)" + folder +
               R"(" disc="/" recursive="true" create="true"/></patch></wiidisc>)";
    }

    [[nodiscard]] static std::string lower(std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
        return text;
    }
};

inline std::vector<PackLayout> read_pack_layouts(const std::filesystem::path& list) {
    std::ifstream in(list, std::ios::binary);
    std::vector<PackLayout> out;
    std::string line;
    while (std::getline(in, line)) {
        if (line.ends_with('\r')) line.pop_back();  // git may write the list with Windows' line ends
        if (line.empty() || line.front() == '#' || line.starts_with("mod\t")) continue;
        const std::size_t one = line.find('\t');
        const std::size_t two = line.rfind('\t');
        if (one == std::string::npos || two == one) return {};
        const std::string mod = line.substr(0, one);
        if (out.empty() || out.back().mod != mod) out.push_back({mod, {}, {}, false});
        PackLayout::File file{line.substr(one + 1u, two - one - 1u), {}, line.substr(two + 1u) == "disc"};
        for (std::size_t at = two + 1u; !file.disc && line.substr(at) != "-" && at <= line.size();) {
            const std::size_t end = std::min(line.find('|', at), line.size());
            file.textures.push_back(line.substr(at, end - at));
            at = end + 1u;
            if (end == line.size()) break;
        }
        out.back().textures.insert(file.textures.begin(), file.textures.end());
        out.back().disc = out.back().disc || file.disc;
        out.back().files.push_back(std::move(file));
    }
    return out;
}

// The rows of the game's names table the layouts' pictures are for, as their Dolphin names describe them.
inline std::vector<galaxy::textures::TextureName> pack_layout_names(const std::vector<PackLayout>& layouts) {
    std::map<std::string, galaxy::textures::TextureName> rows;
    for (const PackLayout& layout : layouts) {
        for (const PackLayout::File& file : layout.files) {
            const auto dolphin = galaxy::textures::parse_dolphin_name(std::filesystem::path(file.path).stem().string());
            for (const std::string& name : file.textures) {
                if (!dolphin) continue;
                galaxy::textures::TextureName row;
                row.name = name;
                row.hash = galaxy::textures::name_hash(name);
                row.image = dolphin->hash;
                row.palette = dolphin->palette;
                row.width = dolphin->width;
                row.height = dolphin->height;
                row.format = static_cast<std::uint8_t>(dolphin->format);
                rows.insert_or_assign(name, row);
            }
        }
    }
    std::vector<galaxy::textures::TextureName> out;
    for (auto& [name, row] : rows) out.push_back(std::move(row));
    return out;
}

}  // namespace galaxy::tests
