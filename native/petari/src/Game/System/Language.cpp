#include "Game/System/Language.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemObjHolder.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include <cstring>
#include <nebula_game_api.h>

extern "C" const NebulaHostServices* nebula_host(void);

namespace {
    // The game's own language folders and their ids.
    const Language cLanguages[] = {
        {LanguageId_JpJapanese, "JpJapanese"}, {LanguageId_UsEnglish, "UsEnglish"}, {LanguageId_UsSpanish, "UsSpanish"},
        {LanguageId_UsFrench, "UsFrench"},     {LanguageId_EuEnglish, "EuEnglish"}, {LanguageId_EuSpanish, "EuSpanish"},
        {LanguageId_EuFrench, "EuFrench"},     {LanguageId_EuGerman, "EuGerman"},   {LanguageId_EuItalian, "EuItalian"},
        {LanguageId_EuDutch, "EuDutch"},
    };
    const u32 cOwnLanguageNum = sizeof(cLanguages) / sizeof(cLanguages[0]);

    // The language folder the host names for this session (language_folder), asked once: one of the game's own, or a
    // language content adds (a language pack's EuPortuguese), which is one more language.
    char sFolder[32];
    u32 sId = LanguageId_UsEnglish;
    bool sIsOwn = true;
    bool sAsked = false;

    void ask() {
        if (sAsked) {
            return;
        }

        sAsked = true;
        const NebulaHostServices* const host = nebula_host();
        if (host->language_folder(host->user, sFolder, sizeof(sFolder)) == 0) {
            // A folder that does not fit is no folder: English, as the game's own fallback.
            std::strcpy(sFolder, "UsEnglish");
        }

        sIsOwn = false;
        sId = LanguageId_Added;
        for (u32 i = 0; i < cOwnLanguageNum; i++) {
            if (std::strcmp(sFolder, cLanguages[i].mName) == 0) {
                sId = cLanguages[i].mId;
                sIsOwn = true;
            }
        }
    }
}  // namespace

namespace MR {
    u32 decideLanguage() {
        ::ask();
        return ::sId;
    }

    // Before the game's objects exist (a mod's start, the boot) the language they will take (GameSystemObjHolder's
    // mLanguage is decideLanguage's).
    u32 getLanguage() {
        const GameSystem* const pSystem = SingletonHolder< GameSystem >::get();
        return pSystem != nullptr && pSystem->mObjHolder != nullptr ? pSystem->mObjHolder->mLanguage : decideLanguage();
    }

    // The folder the session plays (the language is fixed for it).
    const char* getCurrentLanguagePrefix() {
        ::ask();
        return ::sFolder;
    }

    // A folder's release is its first two letters ("Jp", "Us", "Eu", "Kr"); one no release has (a language pack's "Cn")
    // is none of the game's.
    const char* getCurrentRegionPrefix() {
        ::ask();
        if (std::strncmp(::sFolder, "Jp", 2) == 0) {
            return "Jp";
        }
        if (std::strncmp(::sFolder, "Us", 2) == 0) {
            return "Us";
        }
        if (std::strncmp(::sFolder, "Eu", 2) == 0) {
            return "Eu";
        }
        if (std::strncmp(::sFolder, "Kr", 2) == 0) {
            return "Kr";
        }
        return nullptr;
    }

    // The game's own languages, and the one played when content adds it.
    u32 getLanguageNum() {
        ::ask();
        return ::cOwnLanguageNum + (::sIsOwn ? 0 : 1);
    }

    const char* getLanguagePrefixByIndex(u32 index) {
        return index < ::cOwnLanguageNum ? ::cLanguages[index].mName : getCurrentLanguagePrefix();
    }
};  // namespace MR
