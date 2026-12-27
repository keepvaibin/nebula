/* H's services-system conformance mods (contract services-system 11), against the host's system services 1.1
   (native/include/luma_system.h). One source, one case each (-DCASE=n):
   sys-facts          (1)  2221, 2222: facts and display at k 1.
   sys-struct         (2)  2223: facts and display with structs of 8 bytes at k 1.
   sys-clip-text      (3)  2225, 2228: set_text "Luma ✓ 星" at k 1; get_text at k 2 (two takes in the event's call);
                            at k 3 a take after the call and a set_text that is not UTF-8.
   sys-clip-image     (4)  2226: set_image 3x2 with 23 bytes, then with 24, at k 1; get_image at k 2.
   sys-clip-empty     (5)  2227: get_text and get_image on the empty clipboard at k 1.
   sys-clip-limit     (6)  2229: five get_text at k 1.
   sys-clip-cancel    (7)  2230: get_text and cancel at k 1, cancel again; the events counted at k 3.
   sys-clip-twice     (8)  2233: set_text at k 1, get_text at k 2 and at k 3.
   sys-links          (9)  2231: open example.org at k 1 and again at once; example.com at k 2; example.org at k 3.
   sys-links-bad      (10) 2231b: three links the service does not open at k 1.
   sys-clip-declined  (11) 2224: imports system.clipboard (declared; the test declines it): never starts.
   sys-clip-undeclared(11) 2224b: the same code without the permission declared: L506.
   sys-links-declined (12) 2232: imports system.links (declared; declined): never starts.
   sys-links-undeclared(12) 2232b: the same without the permission: L506.
   sys-takeout        (13) 2234: at k 1 set_text, get_text and a link (all answered at once in deterministic mode,
                            their events queued); the run takes the mod out before the next frame's deliveries.
   sys-badptr         (14) 2235 (M-029): at k 1 every pointer facts, display, the clipboard and links read, write or
                            call given wrong (lt_bad.h), then a good set_text; at k 2 a good get_text, whose event's
                            call takes into a wrong buf, then a good one; at k 3 the events counted.
   sys-live           (15) 2236: set_live_pause 1, 2 (not 0 or 1) and 1 again at k 1; 0, 0 again and 1 at k 2; the run
                            takes the mod out after k 2 (its hold ends with it).
   sys-live-crash     (16) 2237: set_live_pause 1 at k 1; at k 5 a write through a null pointer: the guard turns the
                            mod off and the host takes it out, which ends its hold (sys-live-held beside it sees the
                            settings menu hold the scene again).
   sys-live-scene     (17) 2238: on a stage, set_live_pause 1 at k 1; the settings menu opens and the stick is held up
                            under it; at k 4, the menu open, the count starts; at k 2 how often MarioActor::control ran
                            since k 4 and how often the game got the
                            stick (input.game); the menu closes and the stick is held again; at k 3 how often the game
                            got it then.
   sys-live-held      (18) 2239: the same without the live pause: the menu holds the scene.
   sys-live-title     (19) 2240: set_live_pause 1 in its start (at boot); the title ends every hold.
                            2241: set_live_pause 1 again at k 1, at the title; the settings menu's Run benchmark is
                            then refused.
   sys-more           (20) 2242 (system 1.3): at k 1 settings (and with a short struct), random_bytes (two calls, a
                            bad length, a wrong buf), online and the counters: a game counter read, not written; the
                            mod's own added to and read; a 33rd.
   sys-shot           (21) 2243: at k 1 a screenshot to the mod and a second one at once (BUSY); the PICTURE event
                            takes it (a short buffer first, then twice). At k 2 one only saved, one with neither flag
                            nor fn.
   sys-watch          (22) 2244: at k 1 watch_settings; the run turns Reduce motion on in the settings; at k 2 the
                            events and what they said, cancel twice, then five watches.
   Run steps call MR::getRandom(0, 4240 + k) and the hook gives 1. Facts are numbers (lt.h); texts are compared here. */
#include "../loader/lt.h"
#include "../loader/lt_bad.h"
#include <luma_system.h>
#if CASE == 17 || CASE == 18
#include <luma_input.h>
#endif

#ifndef CASE
#error CASE
#endif

__attribute__((unused)) static const LumaSystemService* sys;
__attribute__((unused)) static const LumaSystemClipboardService* clip;
__attribute__((unused)) static const LumaSystemLinksService* links;
#if CASE == 17 || CASE == 18
static const LumaInputService* input;
/* Each run of MarioActor::control (each frame the scene plays), and each of them whose input the game got had the stick
   up. */
static long long ticks, stick_frames, ticks_at, stick_at;

static int32_t control(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    ticks++;
    LumaInputGame g = {.size = sizeof(LumaInputGame)};
    if (input->game(lt_mod, 0, &g) == LUMA_OK && g.stick_y > 0.5f) {
        stick_frames++;
    }
    return 0;
}
#endif

__attribute__((unused)) static int32_t same(const char* a, const char* b) {
    while (*a != 0 && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

__attribute__((unused)) static int32_t length(const char* a) {
    int32_t n = 0;
    while (a[n] != 0) n++;
    return n;
}

/* "Luma ✓ 星": 5 + 3 + 1 + 3 bytes. */
__attribute__((unused)) static const char kText[] = "Luma \xE2\x9C\x93 \xE6\x98\x9F";
__attribute__((unused)) static const uint8_t kPixels[24] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255,
                                                           255, 255, 255, 128, 0, 0, 0, 0, 10, 20, 30, 40};
__attribute__((unused)) static LumaHandle handle, last_handle;
__attribute__((unused)) static uint64_t first_changes;
__attribute__((unused)) static int32_t events;

#if CASE == 21
static uint8_t picture[4096u * 2304u * 4u];
#endif

__attribute__((unused)) static void on_event(void* user, const LumaEvent* event) {
    (void)user;
    events++;
    lt_fact("ev_kind", event->kind);
    lt_fact("ev_status", event->status);
    last_handle = event->handle;
#if CASE == 3 || CASE == 8
    if (event->kind == LUMA_SYSTEM_CLIPBOARD_EVENT_TEXT && event->status == LUMA_OK) {
        lt_fact("ev_value", (long long)event->value);
        char small[5];
        lt_fact("take", clip->take_text(lt_mod, event->handle, small, sizeof(small)));
        lt_fact("take_head", small[0] == 'L' && small[1] == 'u' && small[2] == 'm' && small[3] == 'a' && small[4] == 0);
        char again[32];
        lt_fact("take_again", clip->take_text(lt_mod, event->handle, again, sizeof(again)));
    }
#elif CASE == 21
    if (event->kind == LUMA_SYSTEM_EVENT_PICTURE && event->status == LUMA_OK) {
        const uint32_t width = (uint32_t)(event->value >> 32), height = (uint32_t)event->value;
        const uint64_t bytes = (uint64_t)width * height * 4u;
        lt_fact("wide", width >= 640u && height >= 360u && bytes <= sizeof(picture));
        lt_fact("take_small", sys->take_screenshot(lt_mod, event->handle, picture, bytes - 1u));
        lt_fact("take", sys->take_screenshot(lt_mod, event->handle, picture, sizeof(picture)));
        lt_fact("take_again", sys->take_screenshot(lt_mod, event->handle, picture, sizeof(picture)));
        uint64_t lit = 0, opaque = 0;
        for (uint64_t i = 0; i < bytes; i += 4u) {
            lit += picture[i] > 24u || picture[i + 1u] > 24u || picture[i + 2u] > 24u;
            opaque += picture[i + 3u] == 255u;
        }
        lt_fact("lit", lit > bytes / 4u / 20u);
        lt_fact("opaque", opaque == bytes / 4u);
    }
#elif CASE == 22
    if (event->kind == LUMA_SYSTEM_EVENT_SETTINGS) {
        LumaSystemSettings now = {.size = sizeof(LumaSystemSettings)};
        lt_fact("ev_settings", sys->settings(lt_mod, &now));
        lt_fact("ev_reduce_motion", now.reduce_motion);
        lt_fact("ev_changed", event->value > first_changes && now.changes >= event->value);
        lt_fact("ev_handle", event->handle == handle);
    }
#elif CASE == 14
    if (event->kind == LUMA_SYSTEM_CLIPBOARD_EVENT_TEXT && event->status == LUMA_OK) {
        lt_fact("take_buf_unmapped", clip->take_text(lt_mod, event->handle, (char*)LT_UNMAPPED, 8));
        lt_fact("take_buf_read_only", clip->take_text(lt_mod, event->handle, (char*)LT_READ_ONLY, 8));
        char small[8];
        lt_fact("take_good", clip->take_text(lt_mod, event->handle, small, sizeof(small)));
        lt_fact("take_good_text", small[0] == 'a' && small[1] == 0);
    }
#elif CASE == 4
    if (event->kind == LUMA_SYSTEM_CLIPBOARD_EVENT_IMAGE && event->status == LUMA_OK) {
        lt_fact("ev_width", (long long)(event->value >> 32));
        lt_fact("ev_height", (long long)(event->value & 0xFFFFFFFFull));
        uint8_t got[24];
        lt_fact("take_small", clip->take_image(lt_mod, event->handle, got, 23));
        lt_fact("take", clip->take_image(lt_mod, event->handle, got, sizeof(got)));
        int32_t equal = 1;
        for (int i = 0; i < 24; i++) equal = equal && got[i] == kPixels[i];
        lt_fact("take_same", equal);
    }
#endif
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 4240;
    if (k < 0 || k > 9) return 0;
#if CASE == 1
    if (k == 1) {
        LumaSystemFacts f = {.size = sizeof(LumaSystemFacts)};
        lt_fact("facts", sys->facts(lt_mod, &f));
        lt_fact("platform", f.platform);
        lt_fact("arch", f.arch);
        lt_fact("renderer", f.renderer);
        lt_fact("region", f.region);
        lt_fact("lumacore_major", f.lumacore_major);
        lt_fact("lumacore_minor", f.lumacore_minor);
        lt_fact("clipboard_images", f.clipboard_images);
        lt_fact("game_id_length", length(f.game_id));
        lt_fact("game_id_region", f.game_id[3]);
        /* The language's folder starts with its release's: Us, Eu or Jp (a pack's language may be another's). */
        lt_fact("language_length", length(f.language));
        lt_fact("version_length", length(f.game_version));
        lt_fact("locale_en_us", same(f.locale, "en-US"));
        lt_fact("os_empty", f.os[0] == 0);
        lt_fact("gpu_empty", f.gpu[0] == 0);
        /* 1.2: off outside a verified dev session; reserved 0. A 1.0 or 1.1 mod's 320-byte struct gets no more. */
        lt_fact("dev_mode", f.dev_mode);
        lt_fact("reserved2", f.reserved2);
        LumaSystemFacts old;
        for (unsigned i = 0; i < sizeof(old); i++) ((unsigned char*)&old)[i] = 0xAB;
        old.size = 320;
        lt_fact("facts_320", sys->facts(lt_mod, &old));
        lt_fact("facts_320_untouched", old.dev_mode == 0xABABABABu && old.reserved2 == 0xABABABABu);
        LumaSystemDisplay d = {.size = sizeof(LumaSystemDisplay)};
        lt_fact("display", sys->display(lt_mod, &d));
        lt_fact("width_some", d.width > 0);
        lt_fact("height_some", d.height > 0);
        lt_fact("safe_inside", d.safe_left + d.safe_right < d.width && d.safe_top + d.safe_bottom < d.height);
        lt_fact("changes_some", d.changes >= 1);
        lt_fact("focused", d.focused);
        lt_fact("scale_some", d.scale > 0);
    }
#elif CASE == 2
    if (k == 1) {
        LumaSystemFacts f = {.size = 8};
        lt_fact("facts_8", sys->facts(lt_mod, &f));
        LumaSystemDisplay d = {.size = 8};
        lt_fact("display_8", sys->display(lt_mod, &d));
    }
#elif CASE == 3
    if (k == 1) lt_fact("set", clip->set_text(lt_mod, kText, sizeof(kText) - 1, on_event, 0, &handle));
    if (k == 2) lt_fact("get", clip->get_text(lt_mod, on_event, 0, &handle));
    if (k == 3) {
        char after[8];
        lt_fact("take_after", clip->take_text(lt_mod, last_handle, after, sizeof(after)));
        static const char bad[] = {(char)0xC3, (char)0x28};
        lt_fact("set_bad", clip->set_text(lt_mod, bad, sizeof(bad), on_event, 0, &handle));
        lt_fact("events", events);
    }
#elif CASE == 4
    if (k == 1) {
        lt_fact("set_bad_size", clip->set_image(lt_mod, kPixels, 23, 3, 2, on_event, 0, &handle));
        lt_fact("set", clip->set_image(lt_mod, kPixels, sizeof(kPixels), 3, 2, on_event, 0, &handle));
    }
    if (k == 2) lt_fact("get", clip->get_image(lt_mod, on_event, 0, &handle));
#elif CASE == 5
    if (k == 1) {
        lt_fact("get_text", clip->get_text(lt_mod, on_event, 0, &handle));
        lt_fact("get_image", clip->get_image(lt_mod, on_event, 0, &handle));
    }
    if (k == 2) lt_fact("events", events);
#elif CASE == 6
    if (k == 1) {
        int32_t made = 0;
        int32_t last = 0;
        for (int i = 0; i < 5; i++) {
            LumaHandle h = 0;
            last = clip->get_text(lt_mod, on_event, 0, &h);
            if (last == LUMA_PENDING && h != 0) made++;
        }
        lt_fact("made", made);
        lt_fact("last", last);
    }
#elif CASE == 7
    if (k == 1) {
        lt_fact("get", clip->get_text(lt_mod, on_event, 0, &handle));
        lt_fact("cancel_1", clip->cancel(lt_mod, handle));
        lt_fact("cancel_2", clip->cancel(lt_mod, handle));
    }
    if (k == 3) lt_fact("events", events);
#elif CASE == 8
    if (k == 1) lt_fact("set", clip->set_text(lt_mod, "a", 1, on_event, 0, &handle));
    if (k == 2) lt_fact("get_1", clip->get_text(lt_mod, on_event, 0, &handle));
    if (k == 3) lt_fact("get_2", clip->get_text(lt_mod, on_event, 0, &handle));
#elif CASE == 9
    if (k == 1) {
        lt_fact("open_1", links->open(lt_mod, "https://example.org/luma", on_event, 0, &handle));
        LumaHandle again = 0;
        lt_fact("open_again", links->open(lt_mod, "https://example.org/luma", on_event, 0, &again));
    }
    if (k == 2) lt_fact("open_2", links->open(lt_mod, "https://example.com/", on_event, 0, &handle));
    if (k == 3) lt_fact("open_3", links->open(lt_mod, "https://Example.org/other", on_event, 0, &handle));
    if (k == 4) lt_fact("events", events);
#elif CASE == 10
    if (k == 1) {
        lt_fact("ftp", links->open(lt_mod, "ftp://x", on_event, 0, &handle));
        lt_fact("userinfo", links->open(lt_mod, "https://a@example.org/", on_event, 0, &handle));
        lt_fact("unicode_host", links->open(lt_mod, "https://b\xC3\xBC" "cher.example/", on_event, 0, &handle));
    }
    if (k == 2) lt_fact("events", events);
#elif CASE == 13
    if (k == 1) {
        lt_fact("set", clip->set_text(lt_mod, "a", 1, on_event, 0, &handle));
        lt_fact("get", clip->get_text(lt_mod, on_event, 0, &handle));
        lt_fact("open", links->open(lt_mod, "https://example.org/luma", on_event, 0, &handle));
    }
#elif CASE == 14
    if (k == 1) {
        lt_fact("facts_unmapped", sys->facts(lt_mod, (LumaSystemFacts*)LT_UNMAPPED));
        lt_fact("facts_read_only", sys->facts(lt_mod, (LumaSystemFacts*)LT_READ_ONLY));
        lt_fact("display_unmapped", sys->display(lt_mod, (LumaSystemDisplay*)LT_UNMAPPED));
        lt_fact("display_read_only", sys->display(lt_mod, (LumaSystemDisplay*)LT_READ_ONLY));
        LumaHandle none = 0;
        lt_fact("get_fn_data", clip->get_text(lt_mod, (LumaEventFn)(uintptr_t)LT_DATA_FN, 0, &none));
        lt_fact("get_fn_game", clip->get_text(lt_mod, (LumaEventFn)(uintptr_t)clip->cancel, 0, &none));
        lt_fact("get_out_unmapped", clip->get_text(lt_mod, on_event, 0, (LumaHandle*)LT_UNMAPPED));
        lt_fact("get_out_read_only", clip->get_image(lt_mod, on_event, 0, (LumaHandle*)LT_READ_ONLY));
        lt_fact("set_text_unmapped", clip->set_text(lt_mod, (const char*)LT_UNMAPPED, 4, on_event, 0, &none));
        lt_fact("set_image_unmapped", clip->set_image(lt_mod, (const uint8_t*)LT_UNMAPPED, 24, 3, 2, on_event, 0, &none));
        lt_fact("link_url_unmapped", links->open(lt_mod, (const char*)LT_UNMAPPED, on_event, 0, &none));
        lt_fact("link_fn_game", links->open(lt_mod, "https://example.org/", (LumaEventFn)(uintptr_t)links->cancel, 0, &none));
        lt_fact("link_out_read_only", links->open(lt_mod, "https://example.org/", on_event, 0, (LumaHandle*)LT_READ_ONLY));
        lt_fact("none_written", none == 0);
        lt_fact("set_good", clip->set_text(lt_mod, "a", 1, on_event, 0, &handle));
    }
    if (k == 2) lt_fact("get_good", clip->get_text(lt_mod, on_event, 0, &handle));
    if (k == 3) lt_fact("events", events);
#elif CASE == 15
    if (k == 1) {
        lt_fact("held", sys->set_live_pause(lt_mod, 1));
        lt_fact("bad", sys->set_live_pause(lt_mod, 2));
        lt_fact("held_again", sys->set_live_pause(lt_mod, 1));
    }
    if (k == 2) {
        lt_fact("off", sys->set_live_pause(lt_mod, 0));
        lt_fact("off_again", sys->set_live_pause(lt_mod, 0));
        lt_fact("on", sys->set_live_pause(lt_mod, 1));
    }
#elif CASE == 17 || CASE == 18
    if (k == 1) {
#if CASE == 17
        lt_fact("held", sys->set_live_pause(lt_mod, 1));
#endif
        lt_fact("ticks_before", ticks);
    }
    if (k == 4) {
        ticks_at = ticks;
        stick_at = stick_frames;
    }
    if (k == 2) {
        lt_fact("under_menu", ticks - ticks_at);
        lt_fact("stick_under_menu", stick_frames - stick_at);
        stick_at = stick_frames;
    }
    if (k == 3) lt_fact("stick_after", stick_frames - stick_at);
#elif CASE == 19
    if (k == 1) lt_fact("held_at_title", sys->set_live_pause(lt_mod, 1));
#elif CASE == 20
    if (k == 1) {
        LumaSystemSettings set = {.size = sizeof(LumaSystemSettings)};
        lt_fact("settings", sys->settings(lt_mod, &set));
        lt_fact("changes", set.changes);
        lt_fact("reduce_motion", set.reduce_motion);
        lt_fact("screen_shake", set.screen_shake);
        lt_fact("subtitle_scale", set.subtitle_scale);
        lt_fact("hud_scale", set.hud_scale);
        lt_fact("hud_shape", set.hud_shape);
        lt_fact("button_icons", set.button_icons);
        lt_fact("icons_shown", set.button_icons_shown);
        lt_fact("look", set.look);
        lt_fact("hdr", set.hdr);
        LumaSystemSettings small = {.size = 8u};
        lt_fact("settings_small", sys->settings(lt_mod, &small));
        lt_fact("settings_null", sys->settings(lt_mod, 0));
        uint8_t a[11] = {0}, b[11] = {0};
        lt_fact("random", sys->random_bytes(lt_mod, a, sizeof(a)));
        lt_fact("random_2", sys->random_bytes(lt_mod, b, sizeof(b)));
        int32_t differ = 0;
        for (int i = 0; i < 11; i++) differ |= a[i] != b[i];
        lt_fact("random_differs", differ);
        lt_fact("random_word", (long long)(a[0] | (uint32_t)a[1] << 8 | (uint32_t)a[2] << 16 | (uint32_t)a[3] << 24));
        lt_fact("random_none", sys->random_bytes(lt_mod, a, 0));
        lt_fact("random_huge", sys->random_bytes(lt_mod, a, 65537u));
        uint64_t bits = 0, more = 0;
        lt_fact("bits", sys->random(lt_mod, &bits));
        lt_fact("bits_2", sys->random(lt_mod, &more));
        lt_fact("bits_differ", bits != more);
        lt_fact("random_null", sys->random_bytes(lt_mod, 0, 4));
        lt_fact("random_unmapped", sys->random_bytes(lt_mod, (uint8_t*)LT_UNMAPPED, 4));
        /* A run started with no invitation and no link: none waits. */
        {
            char payload[16] = {0};
            lt_fact("payload_length", sys->take_launch_payload(lt_mod, 0, 0));
            lt_fact("payload", sys->take_launch_payload(lt_mod, payload, sizeof(payload)));
            lt_fact("payload_head", payload[0]);
            lt_fact("payload_null", sys->take_launch_payload(lt_mod, 0, 4));
        }
        uint32_t online = 7;
        lt_fact("online", sys->online(lt_mod, &online));
        lt_fact("online_value", online);
        uint64_t value = 999;
        lt_fact("jumps", sys->stats_get(lt_mod, "jumps", &value));
        lt_fact("jumps_value", value);
        lt_fact("jumps_add", sys->stats_add(lt_mod, "jumps", 5));
        lt_fact("jumps_after", sys->stats_get(lt_mod, "jumps", &value) == LUMA_OK ? (long long)value : -1);
        lt_fact("own_first", sys->stats_get(lt_mod, "taps", &value) == LUMA_OK ? (long long)value : -1);
        lt_fact("own_add", sys->stats_add(lt_mod, "taps", 3));
        lt_fact("own_add_2", sys->stats_add(lt_mod, "taps", 4));
        lt_fact("own", sys->stats_get(lt_mod, "taps", &value) == LUMA_OK ? (long long)value : -1);
        lt_fact("bad_name", sys->stats_add(lt_mod, "Taps!", 1));
        lt_fact("long_name", sys->stats_add(lt_mod, "abcdefghijklmnopqrstu", 1));
        lt_fact("null_name", sys->stats_get(lt_mod, 0, &value));
        char name[4] = {'c', '0', '0', 0};
        int32_t added = 0;
        for (int i = 0; i < 31; i++) {
            name[1] = (char)('0' + i / 10);
            name[2] = (char)('0' + i % 10);
            added += sys->stats_add(lt_mod, name, 1) == LUMA_OK;
        }
        lt_fact("added", added);
        lt_fact("one_too_many", sys->stats_add(lt_mod, "more", 1));
    }
#elif CASE == 21
    if (k == 1) {
        lt_fact("shot", sys->screenshot(lt_mod, 0, on_event, 0, &handle));
        LumaHandle again = 0;
        lt_fact("shot_busy", sys->screenshot(lt_mod, 0, on_event, 0, &again));
        lt_fact("take_outside", sys->take_screenshot(lt_mod, handle, picture, sizeof(picture)));
    }
    if (k == 2) {
        lt_fact("save", sys->screenshot(lt_mod, LUMA_SYSTEM_SCREENSHOT_SAVE, on_event, 0, &handle));
        lt_fact("cancel", sys->cancel(lt_mod, handle));
        LumaHandle again = 0;
        lt_fact("save_again", sys->screenshot(lt_mod, LUMA_SYSTEM_SCREENSHOT_SAVE, on_event, 0, &again));
        lt_fact("no_fn", sys->screenshot(lt_mod, 0, 0, 0, &again));
        lt_fact("unknown_flag", sys->screenshot(lt_mod, 2u, on_event, 0, &again));
        lt_fact("events", events);
    }
#elif CASE == 22
    if (k == 1) {
        LumaSystemSettings now = {.size = sizeof(LumaSystemSettings)};
        lt_fact("reduce_motion", sys->settings(lt_mod, &now) == LUMA_OK ? (long long)now.reduce_motion : -1);
        first_changes = now.changes;
        lt_fact("watch", sys->watch_settings(lt_mod, on_event, 0, &handle));
    }
    if (k == 2) {
        lt_fact("events", events);
        lt_fact("cancel", sys->cancel(lt_mod, handle));
        lt_fact("cancel_again", sys->cancel(lt_mod, handle));
        LumaHandle more = 0;
        int32_t made = 0;
        for (int i = 0; i < 4; i++) made += sys->watch_settings(lt_mod, on_event, 0, &more) == LUMA_OK;
        lt_fact("made", made);
        lt_fact("fifth", sys->watch_settings(lt_mod, on_event, 0, &more));
    }
#elif CASE == 16
    if (k == 1) lt_fact("held", sys->set_live_pause(lt_mod, 1));
    if (k == 5) {
        lt_fact("entered", 1);
        int32_t* volatile nowhere = 0;
        *nowhere = 1;
        lt_fact("survived", 1);
    }
#endif
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
#if CASE == 1 || CASE == 2
    LUMA_SERVICE(sys, LUMA_SYSTEM_NAME, "1.0"),
#elif CASE >= 20 && CASE <= 22
    LUMA_SERVICE(sys, LUMA_SYSTEM_NAME, "1.3"),
#elif CASE == 15 || CASE == 16 || CASE == 19
    LUMA_SERVICE(sys, LUMA_SYSTEM_NAME, "1.1"),
#elif CASE == 17 || CASE == 18
    LUMA_SERVICE(sys, LUMA_SYSTEM_NAME, "1.1"),
    LUMA_SERVICE(input, LUMA_INPUT_NAME, "1.1"),
    LUMA_HOOK_ON("MarioActor::control", "void()", LUMA_AFTER, control),
#elif CASE == 14
    LUMA_SERVICE(sys, LUMA_SYSTEM_NAME, "1.0"),
    LUMA_SERVICE(clip, LUMA_SYSTEM_CLIPBOARD_NAME, "1.0"),
    LUMA_SERVICE(links, LUMA_SYSTEM_LINKS_NAME, "1.0"),
#elif CASE >= 3 && CASE <= 8 || CASE == 11
    LUMA_SERVICE(clip, LUMA_SYSTEM_CLIPBOARD_NAME, "1.0"),
#elif CASE == 9 || CASE == 10 || CASE == 12
    LUMA_SERVICE(links, LUMA_SYSTEM_LINKS_NAME, "1.0"),
#elif CASE == 13
    LUMA_SERVICE(clip, LUMA_SYSTEM_CLIPBOARD_NAME, "1.0"),
    LUMA_SERVICE(links, LUMA_SYSTEM_LINKS_NAME, "1.0"),
#endif
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

#if CASE == 19
LT_START(lt_fact("held", sys->set_live_pause(mod, 1)))
#else
LT_START({})
#endif
/* A stop, so a take-out proves it runs (reload.md 3: takeout.<id> "stopped" is true once its stop ran). */
static void stop(void) {}

LUMA_MOD(imports, start, stop);
