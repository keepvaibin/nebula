#pragma once

namespace MR {
    // The text-layout test (tests/engine/text-layout*): every message of every language the disc has (its message files
    // and its system messages), page by page, laid out in the talk balloon's text box with nothing drawn, once from the
    // text of version 1 and once from its runs (NMSG version 2); each glyph's character, font, place, scale and colours,
    // each page's rectangle and printed width compared. Also each message read into runs by the game (TextRunBuffer)
    // against the cook's runs, and its first page replaced as a text box takes it (Replace against ReplaceRuns). One log
    // line a file, then the whole; returns the pages and messages that differ (a file that cannot be read counts as one).
    u32 checkTextLayout();
    // The sound test (tests/engine/message-sound-tags, P-201): a text of ten sound tags in the balloon's text box, walked
    // once by the step's sound pass, plays each one. 0 when all ten played (and ten were counted).
    u32 checkSoundTags();
    // The screen test (tests/engine/screen-texts*, G7.3): every message of every language through each screen's path on
    // runs against the same path before G7.3 on the text of version 1, read into runs as a box reads it: the game's writer
    // of version 1 (the disc's text, unit for unit), the text without its tags (the settings menu, NebulaText, the host's
    // names), the staff roll's columns, the achievement toast, the tap prompt and NebulaUi's word wrap (by a width of 7 an
    // item: a box's text is set through Replace, which reads the scene's race manager); and NebulaText's tags and the mod
    // surface's texts. One log line a file, then the whole; returns the messages and writers that differ.
    u32 checkScreenTexts();
}  // namespace MR
