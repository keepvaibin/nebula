#pragma once

namespace MR {
    // The text-layout test (tests/engine/text-layout*): every message of every language the disc has (its message files
    // and its system messages) laid out in the talk balloon's text box with nothing drawn: its first page replaced as a
    // text box takes it (ReplaceRuns), then each of its pages from its runs. A file's digest covers each glyph's
    // character, font, place, scale and colours and each layout's rectangle and printed width; the test compares it with
    // the reference recorded from the text's old form before that form was deleted. One log line a file, then the whole;
    // returns the files laid out.
    u32 checkTextLayout();
    // The sound test (tests/engine/message-sound-tags, P-201): a text of ten sound tags in the balloon's text box, walked
    // once by the step's sound pass, plays each one. 0 when all ten played (and ten were counted).
    u32 checkSoundTags();
    // The talk voice test (tests/engine/talk-voices, GitHub 137): the game's messages whose talk voice number is neither
    // none (0, -1) nor a voice of the list, each silent when it is talked.
    u32 checkTalkSounds();
    // The voice of the game message of that number, started as its talk starts it; returns the number (-1 none).
    s32 startMessageTalkSound(u32 index);
    // The screen test (tests/engine/screen-texts*): every message of every language through each screen's path on runs:
    // the text without its tags (the settings menu, NebulaText, the host's names), the staff roll's columns, the
    // achievement toast, the tap prompt and NebulaUi's word wrap (by a width of 7 an item: a box's text is set through
    // ReplaceRuns, which reads the scene's race manager). A file's digest covers what each made; the test compares it with
    // the reference recorded from the paths on the text's old form. One log line a file, then the whole; returns the
    // files read.
    u32 checkScreenTexts();
}  // namespace MR
