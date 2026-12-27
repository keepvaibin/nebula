#pragma once

// A mods' corner panel's key hints (ui.panel_rows' keys, LumaUi and NebulaModPanels): comma-separated items, each
// "key:<name>", "mouse:<button>", "pad:<input>" (a game input, shown as the player's binding of it), "action:<option key>" (one of the panel's mod's own key options) or
// "action:<mod id>/<option key>" (that mod's: a kit's panel drawn for the mod that asked it, MODQA-023), names of
// a-z 0-9 _ - . (lower case) and a mod id as the mods list names it (a pack's member "<pack>+<member>"). An item may
// chord up to four of these with '+' ("key:lctrl+key:f5"), where pad inputs may stand bare ("minus+plus").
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

    // The game inputs "pad:<name>" names, and a chord's bare ones (ui 1.5): "minus+plus".
    inline bool padName(const char* pName, unsigned length) {
        const char* const cNames[] = {"a",         "b",         "one",        "two",         "plus",     "minus",     "home",
                                      "dpad_up",   "dpad_down", "dpad_left",  "dpad_right",  "stick_up", "stick_down", "stick_left",
                                      "stick_right", "c",       "z",          "shake"};
        for (const char* const pKnown : cNames) {
            unsigned i = 0;
            while (i < length && pKnown[i] == pName[i] && pKnown[i] != 0) {
                i++;
            }
            if (i == length && pKnown[i] == 0) {
                return true;
            }
        }
        return false;
    }

    inline bool startsWith(const char* p, const char* pHead) {
        while (*pHead != 0 && *p == *pHead) {
            p++;
            pHead++;
        }
        return *pHead == 0;
    }

    // The bytes of the part that starts at p ("key:<name>", "mouse:<button>", "pad:<input>", "action:..." or a bare
    // pad input), and whether it was bare; 0 when p starts no part.
    inline unsigned part(const char* p, bool* pBare) {
        *pBare = false;
        const char* pName = nullptr;
        bool isAction = false;
        bool isPad = false;
        if (startsWith(p, "key:")) {
            pName = p + 4;
        } else if (startsWith(p, "mouse:")) {
            pName = p + 6;
        } else if (startsWith(p, "pad:")) {
            pName = p + 4;
            isPad = true;
        } else if (startsWith(p, "action:")) {
            pName = p + 7;
            isAction = true;
        } else {
            pName = p;
            isPad = true;
            *pBare = true;
        }
        const char* q = pName;
        if (isAction) {
            const char* m = pName;
            while (idChar(*m)) {
                m++;
            }
            if (*m == '/') {
                if (m == pName || *pName == '+' || m[-1] == '+') {
                    return 0;
                }
                q = m + 1;
            }
        }
        const char* k = q;
        while (nameChar(*k)) {
            k++;
        }
        if (k == q || (isPad && !padName(q, static_cast< unsigned >(k - q)))) {
            return 0;
        }
        return static_cast< unsigned >(k - p);
    }

    // The parts one chord ("key:lctrl+key:f5") joins at most.
    const unsigned cChordParts = 4;

    // Whether `pKeys` is a keys text of that form.
    inline bool valid(const char* pKeys) {
        const char* p = pKeys;
        if (*p == 0) {
            return false;
        }
        while (*p != 0) {
            unsigned parts = 0;
            bool bare = false;
            for (;;) {
                bool isBare;
                const unsigned length = part(p, &isBare);
                if (length == 0 || ++parts > cChordParts) {
                    return false;
                }
                bare = bare || isBare;
                p += length;
                if (*p != '+') {
                    break;
                }
                p++;
            }
            // A bare name is a chord's: alone it would be a key or a button, and it says neither.
            if ((bare && parts < 2) || (*p != 0 && *p != ',')) {
                return false;
            }
            if (*p == ',' && *++p == 0) {
                return false;
            }
        }
        return true;
    }
}  // namespace NebulaPanelKeys
