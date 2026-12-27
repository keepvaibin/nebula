#include "Game/System/LumaText.hpp"

#include "Game/System/LumaHook.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include <luma_text_tags.h>
#include <nebula_text_tags.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

// One list for every mod: a mod's kept runs, each with its text's bytes (the key) and their hash. They are kept while the
// mod runs (luma.h text_runs: the game may hold them), so a mod that shows a changing number has thousands: a lookup goes
// by the hash's chain, not the whole list. The list is the game thread's alone, so it takes no lock.

// LumaScript's generated code holds the game's runs as lumart_runs (lumart.h): six fields of a pointer's size, the
// count padded to one; LumaCore.text_runs writes and runs_text reads them as the game's record.
static_assert(sizeof(TextRuns) == 6 * sizeof(void*) && offsetof(TextRuns, mRunNum) == sizeof(void*) &&
                  offsetof(TextRuns, mArgRuns) == 5 * sizeof(void*),
              "TextRuns is laid out as lumart_runs");

namespace luma {
    namespace text {
        namespace {
            struct Kept {
                const LumaMod* mod;
                uint64_t hash;
                uint64_t size;
                char* bytes;             // malloc'd copy of the text
                TextRunBuffer* runs;     // in the root arena
                uint32_t next;           // the next entry + 1 of its hash's chain, 0 at the end
            };

            Kept* sKept = nullptr;  // malloc'd
            uint32_t sCount = 0;
            uint32_t sRoom = 0;          // a power of two
            uint32_t* sFirst = nullptr;  // malloc'd: each chain's first entry + 1; sRoom chains
            uint32_t sGone = 0;  // entries of mods taken out (mod null), kept until the scene ends

            uint64_t hashOf(const char* p, uint64_t n) {
                uint64_t h = 0xcbf29ce484222325ull;  // FNV-1a
                for (uint64_t i = 0; i < n; i++) {
                    h = (h ^ static_cast< uint8_t >(p[i])) * 0x100000001b3ull;
                }
                return h;
            }

            void chain(uint32_t i) {
                uint32_t& rFirst = sFirst[sKept[i].hash & (sRoom - 1u)];
                sKept[i].next = rFirst;
                rFirst = i + 1u;
            }

            // Every chain anew: the list was moved or entries left it.
            void chainAll() {
                if (sRoom == 0) {
                    return;
                }
                memset(sFirst, 0, sizeof(uint32_t) * sRoom);
                for (uint32_t i = 0; i < sCount; i++) {
                    chain(i);
                }
            }

            struct Sink {
                TextRunBuffer* pRuns;
                void code(uint32_t c) {
                    pRuns->addCode(static_cast< char32_t >(c));
                }
                void tag(uint32_t group, uint32_t number, const uint16_t* pParams, uint32_t num) {
                    pRuns->addTag(static_cast< u8 >(group), static_cast< u16 >(number), pParams, num);
                }
            };

            // Appends to the bytes written so far, counting what does not fit.
            struct Out {
                char* p;
                uint64_t room;  // bytes p holds, the NUL's among them
                uint64_t count;

                void byte(char c) {
                    if (count + 1u < room) {
                        p[count] = c;
                    }
                    count++;
                }
                void bytes(const char* s) {
                    while (*s != 0) {
                        byte(*s++);
                    }
                }
                void number(uint32_t v) {
                    char digits[10];
                    int n = 0;
                    do {
                        digits[n++] = static_cast< char >('0' + v % 10u);
                        v /= 10u;
                    } while (v != 0);
                    while (n > 0) {
                        byte(digits[--n]);
                    }
                }
                void code(uint32_t c) {
                    if (c > 0x10FFFFu || (c >= 0xD800u && c < 0xE000u)) {
                        c = 0xFFFDu;
                    }
                    if (c < 0x80u) {
                        byte(static_cast< char >(c));
                        if (c == '[') {
                            byte('[');
                        }
                    } else if (c < 0x800u) {
                        byte(static_cast< char >(0xC0u | (c >> 6)));
                        byte(static_cast< char >(0x80u | (c & 0x3Fu)));
                    } else if (c < 0x10000u) {
                        byte(static_cast< char >(0xE0u | (c >> 12)));
                        byte(static_cast< char >(0x80u | ((c >> 6) & 0x3Fu)));
                        byte(static_cast< char >(0x80u | (c & 0x3Fu)));
                    } else {
                        byte(static_cast< char >(0xF0u | (c >> 18)));
                        byte(static_cast< char >(0x80u | ((c >> 12) & 0x3Fu)));
                        byte(static_cast< char >(0x80u | ((c >> 6) & 0x3Fu)));
                        byte(static_cast< char >(0x80u | (c & 0x3Fu)));
                    }
                }

                // A tag as the table writes it (luma_text_tag_encode's inverse), or `[tag G T u...]`.
                void tag(uint32_t group, uint32_t id, const u16* pParams, uint32_t num) {
                    const LumaTextTag* const pRow = luma_text_tag_row(group, id, pParams, num);
                    byte('[');
                    if (pRow == nullptr) {
                        bytes("tag ");
                        number(group);
                        byte(' ');
                        number(id);
                        for (uint32_t k = 0; k < num; k++) {
                            byte(' ');
                            number(pParams[k]);
                        }
                    } else {
                        bytes(pRow->word);
                        switch (pRow->arg) {
                        case LUMA_TEXT_ARG_UNIT:
                            byte(' ');
                            number(pParams[0]);
                            break;
                        case LUMA_TEXT_ARG_HIGH:
                            byte(' ');
                            number(static_cast< uint32_t >(pParams[0]) >> 8);
                            break;
                        case LUMA_TEXT_ARG_TAG:
                            byte(' ');
                            number(id);
                            break;
                        case LUMA_TEXT_ARG_NAME:
                            byte(' ');
                            for (uint32_t k = 0; k < num; k++) {
                                byte(static_cast< char >(pParams[k]));
                            }
                            break;
                        case LUMA_TEXT_ARG_INDEX:
                            byte(' ');
                            number(id);
                            byte(' ');
                            number(pParams[3]);
                            break;
                        default:  // NONE, ZERO: the word alone
                            break;
                        }
                    }
                    byte(']');
                }

                void runs(const TextRuns& rText, uint32_t depth) {
                    for (u32 i = 0; i < rText.mRunNum; i++) {
                        const MessageRun& rRun = rText.mRuns[i];
                        if (rRun.mKind == MessageRunKind_Text) {
                            const char32_t* const pCodes = rText.getText(rRun);
                            for (u32 k = 0; k < rRun.mCount; k++) {
                                code(static_cast< uint32_t >(pCodes[k]));
                            }
                        } else if (rRun.mKind == MessageRunKind_Tag) {
                            const MessageTagRecord& rTag = rText.getTag(rRun);
                            if (rTag.mStringForm == MessageTagString_Runs && rText.mArgRuns != nullptr) {
                                // An argument set while playing: what the reader sees there. An argument of an
                                // argument is not made (TextRunBuffer::setArgument copies flat), so one level does.
                                if (depth == 0) {
                                    runs(rText.getArgument(rTag), depth + 1u);
                                }
                            } else {
                                tag(rTag.mGroup, rTag.mTag, rText.getParams(rTag), rTag.mParamNum);
                            }
                        }
                    }
                }
            };

            void dropAt(uint32_t i) {
                delete sKept[i].runs;
                ::free(sKept[i].bytes);
                sKept[i] = sKept[--sCount];
            }
        }  // namespace

        int32_t runs(const LumaMod* pMod, const char* pUtf8, uint64_t size, void* pOut) {
            if (pMod == nullptr || pOut == nullptr || (pUtf8 == nullptr && size != 0)) {
                return -4;
            }
            if (!luma::onGameThread()) {
                return -2;
            }
            const char* const pBytes = pUtf8 != nullptr ? pUtf8 : "";
            const uint64_t hash = hashOf(pBytes, size);
            for (uint32_t at = sRoom != 0 ? sFirst[hash & (sRoom - 1u)] : 0u; at != 0; at = sKept[at - 1u].next) {
                const Kept& rKept = sKept[at - 1u];
                if (rKept.mod == pMod && rKept.hash == hash && rKept.size == size && memcmp(rKept.bytes, pBytes, size) == 0) {
                    const TextRuns view = rKept.runs->view();
                    memcpy(pOut, &view, sizeof(view));
                    return 0;
                }
            }
            if (sCount == sRoom) {
                const uint32_t room = sRoom == 0 ? 16u : sRoom * 2u;
                Kept* const pNew = static_cast< Kept* >(::realloc(sKept, sizeof(Kept) * room));
                if (room <= sRoom || pNew == nullptr) {
                    return -6;
                }
                sKept = pNew;
                uint32_t* const pFirst = static_cast< uint32_t* >(::malloc(sizeof(uint32_t) * room));
                if (pFirst == nullptr) {
                    return -6;
                }
                ::free(sFirst);
                sFirst = pFirst;
                sRoom = room;
                chainAll();
            }
            char* const pCopy = static_cast< char* >(::malloc(static_cast< size_t >(size) + 1u));
            if (pCopy == nullptr) {
                return -6;
            }
            memcpy(pCopy, pBytes, static_cast< size_t >(size));
            pCopy[size] = 0;  // nebula_text::parse reads to a NUL: a NUL inside ends the text there
            // Built in the kernel's arena, whatever is current: a scene's arena goes with its stage, the runs with the mod.
            NebulaArena::CurrentScope scope(NebulaArena::kept());
            TextRunBuffer* const pRuns = new TextRunBuffer();
            if (pRuns == nullptr) {
                ::free(pCopy);
                return -6;
            }
            Sink sink = {pRuns};
            nebula_text::parse(pCopy, sink);
            sKept[sCount++] = Kept{pMod, hash, size, pCopy, pRuns, 0u};
            chain(sCount - 1u);
            const TextRuns view = pRuns->view();
            memcpy(pOut, &view, sizeof(view));
            return 0;
        }

        uint64_t write(const void* pRuns, char* pOut, uint64_t room) {
            Out out = {pOut, pOut != nullptr ? room : 0u, 0u};
            if (pRuns != nullptr) {
                const TextRuns& rText = *static_cast< const TextRuns* >(pRuns);
                if (!rText.isNone()) {
                    out.runs(rText, 0u);
                }
            }
            if (out.room != 0) {
                out.p[out.count < out.room ? out.count : out.room - 1u] = 0;
            }
            return out.count;
        }

        void modGone(const LumaMod* pMod) {
            for (uint32_t i = sCount; i > 0; i--) {
                if (sKept[i - 1u].mod == pMod) {
                    sKept[i - 1u].mod = nullptr;  // no mod asks for it again; the scene's talk or sign may still read it
                    sGone++;
                }
            }
        }

        void sceneGone() {
            if (sGone == 0) {
                return;
            }
            for (uint32_t i = sCount; i > 0 && sGone != 0; i--) {
                if (sKept[i - 1u].mod == nullptr) {
                    dropAt(i - 1u);
                    sGone--;
                }
            }
            chainAll();
        }
    }  // namespace text
}  // namespace luma
