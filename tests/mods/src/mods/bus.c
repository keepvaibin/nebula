/* mods 1.4 (docs/modding/reference/services/mods.md): emit, watch_topic and set_option_choices. CASE 1, bus-a: it
   watches and sends; CASE 2, bus-b: a second mod that answers, and goes on sending after bus-a is taken out. Facts say
   what each saw; the frames are bus-a's own, counted from its first. */
#include "../loader/lt.h"
#include <luma_mods.h>
#include <luma_time.h>

#ifndef CASE
#error CASE
#endif

static const LumaModsService* mods;
static const LumaTimeService* clock_service;
static int frame;

static int same(const char* a, const char* b) {
    while (*a != 0 && *a == *b) ++a, ++b;
    return *a == *b;
}

static int sender_is(uint64_t who, const char* id) {
    LumaModsInfo info;
    info.size = sizeof(info);
    return mods->of_mod(lt_mod, who, &info) == LUMA_OK && same(info.id, id);
}

#if CASE == 1
static int got, got_self, got_other, order, full_got, chain_count, chain_frame, chain_next, stop_got, empty_size;

static void on_a(void* user, const LumaEvent* e) {
    (void)user;
    ++got;
    if (sender_is(e->value, "bus-a")) ++got_self;
    if (sender_is(e->value, "bus-b")) ++got_other;
    if (e->data_size == 2 && ((const char*)e->data)[0] == 'm') order = order * 10 + (((const char*)e->data)[1] - '0') + 1;
}

static void on_full(void* user, const LumaEvent* e) {
    (void)user;
    (void)e;
    ++full_got;
}

static void on_chain(void* user, const LumaEvent* e) {
    (void)user;
    if (chain_count > 0 && frame > chain_frame) ++chain_next;
    chain_frame = frame;
    empty_size = (int)e->data_size;
    if (++chain_count < 4) mods->emit(lt_mod, "w2/chain", 0, 0);
}

static void on_stop(void* user, const LumaEvent* e) {
    (void)user;
    (void)e;
    ++stop_got;
    mods->watch_topic(lt_mod, "w2/stop", 0, 0);
}

static void topic_name(char* out, int n) {
    out[0] = 't';
    out[1] = (char)('0' + n / 10);
    out[2] = (char)('0' + n % 10);
    out[3] = 0;
}

static int read_is(const char* want) {
    char buf[80];
    return mods->option(lt_mod, "track", buf, sizeof(buf)) >= 0 && same(buf, want);
}

static void choices(void) {
    const LumaModsChoice two[] = {{"c", "Third"}, {"d", "Fourth"}};
    const LumaModsChoice off[] = {{"off", "No"}};
    const LumaModsChoice twice[] = {{"c", "One"}, {"c", "Two"}};
    const LumaModsChoice bad_name[] = {{"c", "a\nb"}};
    const LumaModsChoice null_id[] = {{0, "x"}};
    const LumaModsChoice last[] = {{"e", "Fifth"}};
    lt_fact("before", read_is("a"));
    lt_fact("set", mods->set_option_choices(lt_mod, "track", two, 2));
    lt_fact("kept_gone", read_is("a"));
    lt_fact("set_c", mods->set_option(lt_mod, "track", "c"));
    lt_fact("reads_c", read_is("c"));
    lt_fact("set_old", mods->set_option(lt_mod, "track", "a"));
    lt_fact("bad_off", mods->set_option_choices(lt_mod, "track", off, 1));
    lt_fact("bad_twice", mods->set_option_choices(lt_mod, "track", twice, 2));
    lt_fact("bad_name", mods->set_option_choices(lt_mod, "track", bad_name, 1));
    lt_fact("bad_id", mods->set_option_choices(lt_mod, "track", null_id, 1));
    lt_fact("bad_count", mods->set_option_choices(lt_mod, "track", two, 0));
    lt_fact("bad_huge", mods->set_option_choices(lt_mod, "track", two, 0xFFFFFFFFu));
    lt_fact("bad_null", mods->set_option_choices(lt_mod, "track", 0, 1));
    lt_fact("bad_kind", mods->set_option_choices(lt_mod, "flag", two, 2));
    lt_fact("bad_key", mods->set_option_choices(lt_mod, "nothing", two, 2));
    lt_fact("bad_other", mods->set_option_choices(lt_mod, "bus-b/track", two, 2));
    lt_fact("still_c", read_is("c"));
    lt_fact("set_again", mods->set_option_choices(lt_mod, "track", last, 1));
    lt_fact("gone_c", read_is("c"));
}

static void on_frame(void* user, const LumaTimeNow* now) {
    (void)user;
    (void)now;
    ++frame;
    if (frame == 5) {
        lt_fact("self_got", got_self);
        lt_fact("order", order);
        lt_fact("to_b", mods->emit(lt_mod, "w2/from-a", "a", 1));
    } else if (frame == 6) {
        lt_fact("bad_topic_null", mods->emit(lt_mod, 0, "a", 1));
        lt_fact("bad_topic_empty", mods->emit(lt_mod, "", "a", 1));
        lt_fact("bad_topic_line", mods->emit(lt_mod, "a\nb", "a", 1));
        lt_fact("bad_data", mods->emit(lt_mod, "w2/a", 0, 1));
        lt_fact("bad_size", mods->emit(lt_mod, "w2/a", "a", 65537));
        lt_fact("bad_watch", mods->watch_topic(lt_mod, "", on_a, 0));
        lt_fact("no_watcher", mods->emit(lt_mod, "w2/nobody", "a", 1));
    } else if (frame == 8) {
        int ok = 0, i;
        lt_fact("watch_full", mods->watch_topic(lt_mod, "w2/full", on_full, 0));
        for (i = 0; i < 256; ++i) ok += mods->emit(lt_mod, "w2/full", "x", 1) == LUMA_OK;
        lt_fact("sent", ok);
        lt_fact("busy", mods->emit(lt_mod, "w2/full", "x", 1));
    } else if (frame == 12) {
        lt_fact("full_got", full_got);
        lt_fact("free_again", mods->emit(lt_mod, "w2/full", "x", 1));
        mods->watch_topic(lt_mod, "w2/chain", on_chain, 0);
        mods->emit(lt_mod, "w2/chain", 0, 0);
        mods->watch_topic(lt_mod, "w2/stop", on_stop, 0);
        for (int i = 0; i < 3; ++i) mods->emit(lt_mod, "w2/stop", "s", 1);
    } else if (frame == 14) {
        choices();
    } else if (frame == 24) {
        char name[4];
        int held = 0, first = 0, i;
        lt_fact("got_other", got_other);
        lt_fact("got", got);
        lt_fact("chain", chain_count);
        lt_fact("chain_next", chain_next);
        lt_fact("empty_size", empty_size);
        lt_fact("stop_got", stop_got);
        for (i = 0; i < 80; ++i) {
            topic_name(name, i);
            const int32_t r = mods->watch_topic(lt_mod, name, on_full, 0);
            if (r != LUMA_OK) {
                first = r;
                break;
            }
            ++held;
        }
        lt_fact("limit", first);
        lt_fact("held", held);
    }
}

static void begin(void) {
    frame = got = got_self = got_other = order = full_got = chain_count = chain_next = stop_got = 0;
    lt_fact("watch", mods->watch_topic(lt_mod, "w2/a", on_a, 0));
    lt_fact("emit", mods->emit(lt_mod, "w2/a", "m0", 2) + mods->emit(lt_mod, "w2/a", "m1", 2) +
                        mods->emit(lt_mod, "w2/a", "m2", 2));
    lt_fact("inside", got);
    clock_service->on_frame(lt_mod, on_frame, 0);
}
#else
static int b_got, b_from_a, after_gone_done;

static void on_from_a(void* user, const LumaEvent* e) {
    (void)user;
    ++b_got;
    b_from_a = sender_is(e->value, "bus-a");
}

static void on_frame(void* user, const LumaTimeNow* now) {
    (void)user;
    (void)now;
    ++frame;
    if (frame == 10) {
        lt_fact("b_sent", mods->emit(lt_mod, "w2/a", "b", 1));
    } else if (frame == 20) {
        lt_fact("b_got", b_got);
        lt_fact("b_from_a", b_from_a);
    } else if (frame > 40 && frame < 80) {
        mods->emit(lt_mod, "w2/a", "late", 4);
    } else if (frame == 80 && !after_gone_done) {
        after_gone_done = 1;
        lt_fact("after_gone", mods->emit(lt_mod, "w2/a", "end", 3));
    }
}

static void begin(void) {
    frame = b_got = b_from_a = after_gone_done = 0;
    mods->watch_topic(lt_mod, "w2/from-a", on_from_a, 0);
    clock_service->on_frame(lt_mod, on_frame, 0);
}
#endif

static const LumaImport imports[] = {
    LUMA_SERVICE(mods, LUMA_MODS_NAME, "1.4"),
    LUMA_SERVICE(clock_service, LUMA_TIME_NAME, "1.0"),
};

LT_START(begin())
LUMA_MOD(imports, start, 0);
