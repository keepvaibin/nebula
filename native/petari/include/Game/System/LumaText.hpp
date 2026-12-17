#pragma once

// A mod's texts in the game's runs (LumaCore.text_runs and runs_text): the game's message form (TextRuns) is the one
// every text of the game takes since G7.5b, so a mod's text that goes where runs go is parsed into runs here, its
// message tags written in brackets (luma_text_tags.h), and kept while the mod runs: the same text of one mod gives the
// same runs, which the game may hold as it holds a message file's (a talk's balloon, a name plate). They go with the
// mod (modGone), as the texts the LumaScript runtime keeps for the game do. runs_text writes runs back as such a text.

#include <luma.h>
#include <stdint.h>

namespace luma {
    namespace text {
        // pUtf8 (size bytes, no NUL needed; a NUL inside ends nothing) as runs, written to *pOut (the game's
        // TextRuns). 0: written; -2: not on the game thread (the game's arenas take blocks there alone); -4: a null
        // mod, out or text with a size; -6: no memory. Nothing is said.
        int32_t runs(const LumaMod* pMod, const char* pUtf8, uint64_t size, void* pOut);
        // The runs at pRuns (the game's TextRuns) as UTF-8 with the tags in brackets ("[[" for a '['; a tag the
        // table has no row for as "[tag G T u...]"; a tag's argument set while playing as its own text, in place),
        // its first room - 1 bytes and a NUL written to pOut when room is not 0. Returns the bytes the whole text
        // takes, without the NUL (0 for none or null runs). Any thread; it reads only the runs.
        uint64_t write(const void* pRuns, char* pOut, uint64_t room);
        // The mod is taken out or stopped (LumaLoader): its runs are given to no one again, and freed when the scene ends, whose talks and
        // signs may still read them.
        void modGone(const LumaMod* pMod);
        void sceneGone();
    }  // namespace text
}  // namespace luma
