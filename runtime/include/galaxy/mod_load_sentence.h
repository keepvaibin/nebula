// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The Mods page's sentence for a mod library the system did not load (mod_plugins.cpp), from the loader's reason. Its
// own header so that a test reads it without the loader.
#pragma once

#include <string>

namespace galaxy::mods {

// load_error()'s words as the Mods page says them: the three a mod's author meets by their rows (on Linux and Android
// read from the dynamic loader's message: glibc's and bionic's), a Windows error by its number, anything else as "did
// not load", the loader's own words in the log.
[[nodiscard]] inline std::string plugin_load_sentence(const std::string& why) {
    const auto has = [&why](const char* part) { return why.find(part) != std::string::npos; };
    // dyld's refusals of a library without a signature the system takes (a Mac's library validation, an iPhone's code
    // signing): its code did not start because it is not signed, not because the file is wrong.
    if (has("missing code signature") || has("code signature invalid") || has("not valid for use in process") ||
        has("library load disallowed by system policy")) {
        return "ITS CODE DID NOT START. IT IS NOT SIGNED";
    }
    if (has("incompatible architecture")) {
        return "ITS CODE DID NOT START. IT IS NOT FOR THIS KIND OF COMPUTER";
    }
    if (why == "a library it needs isn't there" || has("cannot open shared object file") || (has("library \"") && has("\" not found"))) {
        return "ITS CODE DID NOT START. A LIBRARY IT NEEDS ISN'T THERE";
    }
    if (why == "it was built for another version of the game" || has("undefined symbol") || has("cannot locate symbol")) {
        return "ITS CODE DID NOT START. IT WAS BUILT FOR ANOTHER VERSION OF THE GAME";
    }
    if (why == "it is not for this kind of computer" || has("wrong ELF class") || has("invalid ELF header") || has("bad ELF magic") ||
        has(" instead of EM_") || has("unexpected e_machine")) {
        return "ITS CODE DID NOT START. IT IS NOT FOR THIS KIND OF COMPUTER";
    }
    if (why.starts_with("error ")) return "ITS CODE DID NOT LOAD (ERROR " + why.substr(6) + ")";
    return "ITS CODE DID NOT LOAD";
}

}  // namespace galaxy::mods
