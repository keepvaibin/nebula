// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/text_fonts.h"

namespace galaxy::ui {

TextFontSet text_font_set(std::string_view column) noexcept {
    if (column == "JpJapanese") return {"jp", "jp"};
    if (column == "KrKorean") return {"kr", "kr"};
    if (column == "CnSimpChinese") return {"cn", "cn"};
    if (column == "TwTradChinese") return {"tw", "tw"};
    return {"latin", "jp"};
}

std::filesystem::path text_fonts_file(const std::filesystem::path& named, const std::filesystem::path& package) {
    if (!named.empty()) return named;
    return package.empty() ? package : package / "fonts" / "nebula-fonts.pak";
}

bool TextFonts::open(const std::filesystem::path& file) {
    open_ = !file.empty() && store_.open(file);
    return open_;
}

const void* TextFonts::part(std::string_view column, Part which, std::uint64_t& size) const {
    size = 0;
    if (!open_) return nullptr;
    const TextFontSet names = text_font_set(column);
    std::string path = "/NebulaText/";
    path += which == Part::Wide ? std::string(names.region) + "-wide.nfnt"
            : which == Part::Kerning ? std::string(names.set) + ".kern"
                                     : std::string(names.set) + ".nfnt";
    const std::optional<assets::Entry> entry = store_.find(path);
    if (!entry || entry->folder) return nullptr;
    const void* const data = store_.map(entry->position, static_cast<std::size_t>(entry->length));
    if (data != nullptr) size = entry->length;
    return data;
}

}  // namespace galaxy::ui
