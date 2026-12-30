/* What a changed option asks for on the Mods page. The player turns the one toggle on in the menu and saves.
   opt-live (1) watches its options (mods.watch_options): told of the change while it runs, so no restart is asked for.
   opt-once (2) reads the option at its start alone, so the game asks to restart. */
#include "../loader/lt.h"
#include <luma_mods.h>

#ifndef CASE
#error CASE
#endif

static const LumaModsService* mods;

#if CASE == 1
static void changed(void* user, const LumaEvent* event) {
    char buf[8];
    (void)user;
    (void)event;
    const int64_t n = mods->option(lt_mod, "calm", buf, sizeof(buf));
    lt_fact("told_on", n == 2 && buf[0] == 'o' && buf[1] == 'n');
}

static void begin(void) { lt_fact("watch", mods->watch_options(lt_mod, changed, 0)); }
#else
static void begin(void) { lt_fact("read", mods->option(lt_mod, "calm", 0, 0) > 0); }
#endif

static const LumaImport imports[] = {
    LUMA_SERVICE(mods, LUMA_MODS_NAME, "1.0"),
};

LT_START({ begin(); })
LUMA_MOD(imports, start, 0);
