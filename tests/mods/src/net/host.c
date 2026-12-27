/* net-host: net.internet's request_host (1.5). Run steps call MR::getRandom(0, 4500 + k) and the hook gives 1.
   k 1: a local name (DENIED, nothing asked); relay.example.org (PENDING: the player is asked); a second question
   while the first is up (BUSY). The HOST event: its status and whether it names the host. k 2: an allowed server
   again (PENDING, no question), a refused one (DENIED). k 3: a later start: the same server alone (PENDING: allowed
   before, no question; or asked again after the player took it back). */
#include "../loader/lt.h"
#include <luma_net.h>

static const LumaNetInternetService* inet;
static int32_t events;

static void on_host(void* user, const LumaEvent* event) {
    (void)user;
    if (event->kind != LUMA_NET_EVENT_HOST) return;
    events++;
    const char* name = (const char*)event->data;
    lt_fact(events == 1 ? "host_status" : "again_status", event->status);
    lt_fact(events == 1 ? "host_bytes" : "again_bytes", (long long)event->data_size);
    lt_fact("host_first", name != 0 && event->data_size > 0 ? name[0] : 0);
}

static int32_t step(int32_t k) {
    static const char why[] = "To play with your friends.";
    if (k == 1) {
        lt_fact("local_name", inet->request_host(lt_mod, "localhost", why, on_host, 0));
        lt_fact("ask", inet->request_host(lt_mod, "relay.example.org", why, on_host, 0));
        lt_fact("ask_twice", inet->request_host(lt_mod, "other.example.org", why, on_host, 0));
    }
    if (k == 2) {
        lt_fact("events", events);
        lt_fact("again", inet->request_host(lt_mod, "relay.example.org", why, on_host, 0));
    }
    if (k == 3) {
        lt_fact("kept", inet->request_host(lt_mod, "relay.example.org", why, on_host, 0));
    }
    return 0;
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 4500;
    if (k >= 1 && k <= 9) (void)step(k);
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(inet, LUMA_NET_INTERNET_NAME, "1.5"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
