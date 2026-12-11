#pragma once

// A mods' corner panel's key hints (ui.panel_rows' keys, LumaUi and NebulaModPanels): comma-separated items, each
// "key:<name>", "mouse:<button>", "action:<option key>" (one of the panel's mod's own key options) or
// "action:<mod id>/<option key>" (that mod's: a kit's panel drawn for the mod that asked it, MODQA-023), names of
// a-z 0-9 _ - . (lower case) and a mod id as the mods list names it (a pack's member "<pack>+<member>").
namespace NebulaPanelKeys {
    inline bool idChar(char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '+';
    }

    inline bool nameChar(char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
    }

    // An action item's name ("<option key>" or "<mod id>/<option key>", `length` bytes): the mod it names (none: the
    // panel's own, `modLength` 0) and its option key.
    struct Action {
        const char* pMod;
        unsigned modLength;
        const char* pKey;
        unsigned keyLength;
    };
    inline Action action(const char* pName, unsigned length) {
        for (unsigned i = 0; i < length; i++) {
            if (pName[i] == '/') {
                return {pName, i, pName + i + 1, length - i - 1};
            }
        }
        return {pName, 0, pName, length};
    }

    // Whether `pKeys` is a keys text of that form.
    inline bool valid(const char* pKeys) {
        const char* p = pKeys;
        if (*p == 0) {
            return false;
        }
        while (*p != 0) {
            const char* pName = nullptr;
            bool isAction = false;
            if (p[0] == 'k' && p[1] == 'e' && p[2] == 'y' && p[3] == ':') {
                pName = p + 4;
            } else if (p[0] == 'm' && p[1] == 'o' && p[2] == 'u' && p[3] == 's' && p[4] == 'e' && p[5] == ':') {
                pName = p + 6;
            } else if (p[0] == 'a' && p[1] == 'c' && p[2] == 't' && p[3] == 'i' && p[4] == 'o' && p[5] == 'n' && p[6] == ':') {
                pName = p + 7;
                isAction = true;
            } else {
                return false;
            }
            const char* q = pName;
            if (isAction) {
                const char* m = pName;
                while (idChar(*m)) {
                    m++;
                }
                if (*m == '/') {
                    if (m == pName || *pName == '+' || m[-1] == '+') {
                        return false;
                    }
                    q = m + 1;
                }
            }
            const char* k = q;
            while (nameChar(*k)) {
                k++;
            }
            if (k == q || (*k != 0 && *k != ',')) {
                return false;
            }
            p = *k == ',' ? k + 1 : k;
            if (*k == ',' && *p == 0) {
                return false;
            }
        }
        return true;
    }
}  // namespace NebulaPanelKeys
