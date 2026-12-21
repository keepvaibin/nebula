// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A text of several sentences as its sentences, each a line of a settings screen (a screen's line is one row and is
// not broken: MODQA-069). A sentence ends at ". ", "! " or "? ", or at a full-width full stop, exclamation or question
// mark (the Japanese and Chinese texts'); the spaces after it are dropped. A text of one sentence is itself.

#include <string>
#include <vector>

namespace galaxy::ui {

[[nodiscard]] inline std::vector<std::string> sentences_of(const std::string& text) {
    std::vector<std::string> out;
    std::string current;
    for (std::size_t i = 0; i < text.size();) {
        const bool wide = text.compare(i, 3u, "\xE3\x80\x82") == 0 || text.compare(i, 3u, "\xEF\xBC\x81") == 0 ||
                          text.compare(i, 3u, "\xEF\xBC\x9F") == 0;
        const bool narrow =
            (text[i] == '.' || text[i] == '!' || text[i] == '?') && i + 1u < text.size() && text[i + 1u] == ' ';
        if (!wide && !narrow) {
            current += text[i];
            ++i;
            continue;
        }
        const std::size_t mark = wide ? 3u : 1u;
        current.append(text, i, mark);
        i += mark;
        while (i < text.size() && text[i] == ' ') ++i;
        out.push_back(std::move(current));
        current.clear();
    }
    if (!current.empty()) out.push_back(std::move(current));
    return out;
}

}  // namespace galaxy::ui
