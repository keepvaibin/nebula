/* mods.install 1.1's propose_stack (docs/modding/reference/services/mods.md): the conformance mod. A test's step calls
   MR::getRandom(0, 6200 + k) and the hook answers 1.
     1 each mistake, the list as it is, then a change (the screen opens) and a second ask while it is up
     2 ask again at once after the player's no
     3 the list with stack-b on: a question in the first start, refused as the list there is once the player applied it and
       the game started again
     4 a long list: eleven mods the player lacks among the changes, long names too
     5 a session save is begun and, in the same step, the change of 1: the question comes up while the game resets */
#include "../loader/lt.h"
#include <luma_mods.h>
#include <luma_save.h>

static const LumaModsInstallService* install;
static const LumaSaveSessionService* session;
static int answers;

static void done(void* user, const LumaEvent* event) {
    (void)user;
    lt_fact("answers", ++answers);
    lt_fact("status", event->status);
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 6200;
    if (k < 0 || k > 9) return 0;
    LumaHandle request = 0;
    if (k == 1) {
        lt_fact("null", install->propose_stack(lt_mod, 0, done, 0, &request));
        lt_fact("form", install->propose_stack(lt_mod, "stack-b\n", done, 0, &request));
        lt_fact("twice", install->propose_stack(lt_mod, "+stack-b\n-stack-b\n", done, 0, &request));
        lt_fact("no_fn", install->propose_stack(lt_mod, "+stack-b\n", 0, 0, &request));
        lt_fact("same", install->propose_stack(lt_mod, "+luma-test\n+stack-a\n-stack-b\n", done, 0, &request));
        lt_fact("ask", install->propose_stack(lt_mod, "+stack-a\n+luma-test\n+stack-b\n+not-here\n", done, 0, &request));
        lt_fact("second", install->propose_stack(lt_mod, "+stack-b\n", done, 0, &request));
    } else if (k == 2) {
        lt_fact("after_no", install->propose_stack(lt_mod, "+luma-test\n+stack-b\n+stack-a\n", done, 0, &request));
    } else if (k == 3) {
        lt_fact("wanted", install->propose_stack(lt_mod, "+luma-test\n+stack-a\n+stack-b\n", done, 0, &request));
    } else if (k == 4) {
        lt_fact("long", install->propose_stack(lt_mod, "+stack-a\n+luma-test\n+stack-b\n"
                                                         "+a-galaxy-of-galaxies\n"
                                                         "+low-gravity\n"
                                                         "+more-toads\n"
                                                         "+new-power-ups\n"
                                                         "+online-races\n"
                                                         "+the-longest-name-a-mod-of-this-list-can-have-here\n"
                                                         "+second-quest\n"
                                                         "+night-comets\n"
                                                         "+old-camera\n"
                                                         "+speedrun-timer\n"
                                                         "+winter-theme\n",
                                               done, 0, &request));
    } else if (k == 5) {
        lt_fact("begin", session->begin(lt_mod));
        lt_fact("ask", install->propose_stack(lt_mod, "+stack-a\n+luma-test\n+stack-b\n+not-here\n", done, 0, &request));
    } else if (k == 6) {
        lt_fact("session", session->state(lt_mod));
    }
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(install, "mods.install", "1.1"),
    LUMA_SERVICE(session, "save.session", "1.0"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
