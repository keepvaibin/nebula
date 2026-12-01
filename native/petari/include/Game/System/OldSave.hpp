#pragma once

// Reading a Wii save: a version 2 file holds its numbers with the most significant byte first. This is on only while the
// importer's conversion reads one of its files (SaveDataHandler::readOld, through OldSaveOrder); the game's load never
// reads a console save, so never sets it. It is the game's one place that knows another byte order.

inline bool gOldSaveOrder = false;

// The Wii's order for one file's read: on (when asked) for the scope, off after it whatever the read did.
class OldSaveOrder {
public:
    explicit OldSaveOrder(bool on) {
        gOldSaveOrder = on;
    }
    ~OldSaveOrder() {
        gOldSaveOrder = false;
    }
    OldSaveOrder(const OldSaveOrder&) = delete;
    OldSaveOrder& operator=(const OldSaveOrder&) = delete;
};

// A scalar of the save being read, in host order.
template < typename T >
inline T saveScalar(T value) {
    if (!gOldSaveOrder) {
        return value;
    }

    unsigned char bytes[sizeof(T)];
    __builtin_memcpy(bytes, &value, sizeof(T));
    for (unsigned long i = 0; i < sizeof(T) / 2; i++) {
        const unsigned char swapped = bytes[i];
        bytes[i] = bytes[sizeof(T) - 1 - i];
        bytes[sizeof(T) - 1 - i] = swapped;
    }
    __builtin_memcpy(&value, bytes, sizeof(T));
    return value;
}
