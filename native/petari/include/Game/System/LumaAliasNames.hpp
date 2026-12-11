#pragma once

// A placement's name for a mod's kind, "<mod id>/<name>" (std alias_class: LumaKit's actor, area, gravity, item and ride
// kinds), and the alias a pack's member gets: the kit names the kind by the member's id in the mods list,
// "<pack id>+<mod id>/<name>", while the member's own stage files place "<mod id>/<name>" (MODQA-045). Names compare
// as the class table's do, ASCII case ignored.
namespace LumaAliasNames {
    inline char lower(char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }

    inline unsigned length(const char* p) {
        unsigned n = 0;
        while (p[n] != 0) {
            n++;
        }
        return n;
    }

    // `pAlias` is "<pack id>+" then `pName`, which names a mod's kind: "<mod id>/<name>", a mod id with no '+' (a mod's
    // own id; a pack id has neither '+' nor '/').
    inline bool memberAliasOf(const char* pAlias, const char* pName) {
        if (pAlias == nullptr || pName == nullptr) {
            return false;
        }
        const unsigned nameLength = length(pName);
        unsigned slash = 0;
        while (slash < nameLength && pName[slash] != '/') {
            if (pName[slash] == '+') {
                return false;
            }
            slash++;
        }
        if (slash == 0 || slash + 1u >= nameLength) {
            return false;
        }
        const unsigned aliasLength = length(pAlias);
        if (aliasLength < nameLength + 2u) {
            return false;
        }
        const unsigned pack = aliasLength - nameLength - 1u;  // the pack id's bytes
        if (pAlias[pack] != '+') {
            return false;
        }
        for (unsigned i = 0; i < pack; i++) {
            if (pAlias[i] == '/' || pAlias[i] == '+') {
                return false;
            }
        }
        for (unsigned i = 0; i < nameLength; i++) {
            if (lower(pAlias[pack + 1u + i]) != lower(pName[i])) {
                return false;
            }
        }
        return true;
    }
}  // namespace LumaAliasNames
