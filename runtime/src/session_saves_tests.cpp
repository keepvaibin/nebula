// Where a save request goes while a mod's session save is on (galaxy/session_saves.h).
#include "galaxy/session_saves.h"

#include <cstdio>
#include <string>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

struct Got {
    bool taken = false;
    std::int32_t result = 99;
    std::string bytes;
};

Got ask(galaxy::SessionSaves& saves, int op, const char* name, std::string write = {}) {
    char buffer[64] = {};
    std::memcpy(buffer, write.data(), write.size());
    std::uint32_t length = 0;
    Got got;
    got.taken = saves.take(op, name, buffer, op == NEBULA_SAVE_WRITE ? static_cast<std::uint32_t>(write.size()) : sizeof(buffer),
                           &length, &got.result);
    if (got.taken && op == NEBULA_SAVE_READ && got.result == NEBULA_SAVE_DONE) got.bytes.assign(buffer, length);
    return got;
}

}  // namespace

int main() {
    galaxy::SessionSaves saves;
    check(!ask(saves, NEBULA_SAVE_WRITE, "Nebula.sav", "disk").taken, "off: a write is the disk's");
    check(!ask(saves, NEBULA_SAVE_READ, "Nebula.sav").taken, "off: a read is the disk's");

    saves.set_mode(NEBULA_SAVE_SESSION_MEMORY);
    check(ask(saves, NEBULA_SAVE_READ, "Nebula.sav").result == NEBULA_SAVE_NO_FILE, "a session starts with no files");
    check(ask(saves, NEBULA_SAVE_WRITE, "Nebula.sav", "one").result == NEBULA_SAVE_DONE, "a session's write is taken");
    check(ask(saves, NEBULA_SAVE_READ, "Nebula.sav").bytes == "one", "a session reads what it wrote");
    check(ask(saves, NEBULA_SAVE_DELETE, "Nebula.sav").taken, "a session's delete is taken");
    check(ask(saves, NEBULA_SAVE_WRITE, "luma/replaced/mario1", "old").taken, "save.game's kept copy stays in memory");
    check(!ask(saves, NEBULA_SAVE_WRITE, "luma/a-mod.bin", "kv").taken, "save.global's file stays the disk's");
    ask(saves, NEBULA_SAVE_WRITE, "Nebula.sav", "two");

    saves.set_mode(NEBULA_SAVE_SESSION_RESTORING);
    check(!ask(saves, NEBULA_SAVE_READ, "Nebula.sav").taken, "restoring: the player's file is read");
    for (const int op : {NEBULA_SAVE_WRITE, NEBULA_SAVE_DELETE}) {
        const Got got = ask(saves, op, "Nebula.sav", "three");
        check(got.taken && got.result == NEBULA_SAVE_FAILED, "restoring: no write reaches the disk");
    }

    saves.set_mode(NEBULA_SAVE_SESSION_OFF);
    check(!ask(saves, NEBULA_SAVE_WRITE, "Nebula.sav", "disk").taken, "off again: the disk's");
    saves.set_mode(NEBULA_SAVE_SESSION_MEMORY);
    check(ask(saves, NEBULA_SAVE_READ, "Nebula.sav").result == NEBULA_SAVE_NO_FILE, "nothing is left of the last session");

    std::printf(failures == 0 ? "session saves: all passed\n" : "session saves: %d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
