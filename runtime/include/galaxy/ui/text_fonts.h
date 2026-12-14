// SPDX-License-Identifier: GPL-3.0-only
// nebula-fonts.pak (crates/nebula-import cook/text_fonts.rs), the fonts made from outlines that draw the game's text in its 14
// languages: a store of its own at fonts/ beside the program, or where --text-fonts says. The game asks for its language's files once
// (NebulaHostServices::text_font).
#pragma once

#include "galaxy/asset_store.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace galaxy::ui {

// The set of files that draws a column of localization/NebulaText.tsv ("latin", "jp", "kr", "cn", "tw"), and its region's file
// of the characters the set leaves ("jp" for latin and jp). A column of none of the 14 languages reads as the latin set.
struct TextFontSet {
    std::string_view set;
    std::string_view region;
};
[[nodiscard]] TextFontSet text_font_set(std::string_view column) noexcept;

// Where the fonts are: `named` (--text-fonts), else fonts/nebula-fonts.pak in the package's folder, else nowhere.
[[nodiscard]] std::filesystem::path text_fonts_file(const std::filesystem::path& named, const std::filesystem::path& package);

class TextFonts {
public:
    // Part of a language's fonts, as NEBULA_TEXT_FONT_* numbers them.
    enum class Part : std::uint32_t { Set = 0, Wide = 1, Kerning = 2 };

    // The fonts in `file`; false, and no part found, when it is none.
    bool open(const std::filesystem::path& file);
    // The part's bytes for a language's column, where they are mapped for as long as this lives; null, with a size of 0,
    // when the fonts have none.
    [[nodiscard]] const void* part(std::string_view column, Part which, std::uint64_t& size) const;

private:
    assets::AssetStore store_;
    bool open_ = false;
};

}  // namespace galaxy::ui
