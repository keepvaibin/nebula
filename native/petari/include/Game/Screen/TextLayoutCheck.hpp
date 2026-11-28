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
}  // namespace MR
