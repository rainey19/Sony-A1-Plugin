/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Third-party lens behind a Sony SEL14TC (ILCE-1 4.00). Included by unified_precap.c and run only by
 * its owner thread. See docs/en/Lens-Protocol.md.
 *
 * The converter answers with its own identity (lens ID 0x80FE), advertises only 21 messages and sets
 * bit 0 of message 0x4E, which ends lens startup. Three 4-byte CP changes and two small routines, all in
 * RAM. The first two changes are the same as in src/lens-tc/lens_tc_test.c:
 *
 *   accept    0x003AE68C  ignore that bit.
 *   messages  0x009894E4  also allow the messages a third-party lens needs, only on devices that
 *                         advertise message 0x4E.
 *   screen    0x001561D8  the CP draws the F-number on the camera's screens itself. Move it one stop just
 *                         before it is turned into text. That value has no other use.
 *
 * The CP applies the first two when it next starts a lens. A lens attached later needs nothing else, but:
 *
 *   refused  A lens refused before the patch is restarted once with the CP's own restart request.
 *   resumed  After a power switch the CP resumes the lens with the short message list. Restarting it
 *            cuts its power, which visibly jolts the stabilizer. The CP looks up its list for every
 *            message it sends, so the missing entries are switched on in place instead. That is only
 *            done if the data a full start would have fetched is still in the lens record, and that
 *            data asks for no extra setup (tc_can_fill). Otherwise the lens is restarted.
 *
 * Nothing is sent to the CP during power-off. After a wake the CP code is read again, because it may
 * have been reloaded from flash. For USB, plugin exit and Off, all sites go back to stock first.
 */
#define TC_ACCEPT_VA     0x003AE68Cu
#define TC_ACCEPT_STOCK  0x81F6F040u
#define TC_ACCEPT_PATCH  0x8000F3AFu
#define TC_ACCEPT_FNV_S  0x83427AC158111841ull /* whole 4 KiB page, stock and patched */
#define TC_ACCEPT_FNV_P  0x16394368D6B6AE86ull
#define TC_MSG_VA        0x009894E4u
#define TC_MSG_STOCK     0x42087840u
#define TC_MSG_PATCH     0xF53CF1B8u /* bl TC_CAVE_VA */
#define TC_MSG_FNV_S     0xF71FF95FDF494121ull
#define TC_MSG_FNV_P     0xE094448B6D1D61F7ull
#define TC_DRAW_VA       0x001561D8u
#define TC_DRAW_STOCK    0x70FFF64Fu /* movw r0, #0xffff */
#define TC_DRAW_PATCH    0xD6D6F1EBu /* bl TC_CAVE_VA + sizeof k_tc_cave */
#define TC_DRAW_FNV_S    0x184ED66AD194AE4Cull
#define TC_DRAW_FNV_P    0x42036AE79F411EC6ull
#define TC_CAVE_VA       0x00F41F60u /* unused RX tail after the Stage 1 handler and its self-test slot */

#define TC_REC_PTR       0x01486C2Cu
#define TC_REC_VA        0x01AD5C70u
#define TC_STARTUP_VA    0x0148700Cu
#define TC_ALLOWED_VA    0x0123CF98u
#define TC_RESTART_VA    0x0156E986u /* one-shot byte; the CP clears it during lens power-down */

#define TC_LOG           0x7410u

static const u8 k_tc_cave[40] = {
    0x40, 0x78,             /*     ldrb r0, [r0, #1]    displaced */
    0x2b, 0x68,             /*     ldr  r3, [r5]        lens record */
    0x9b, 0x7a,             /*     ldrb r3, [r3, #10]   */
    0x9b, 0x06,             /*     lsls r3, r3, #26     message 0x4E advertised? */
    0x04, 0xd5,             /*     bpl  1f              */
    0x0c, 0x2a,             /*     cmp  r2, #12         */
    0x02, 0xd8,             /*     bhi  1f              */
    0x02, 0xa3,             /*     adr  r3, extra       */
    0x9b, 0x5c,             /*     ldrb r3, [r3, r2]    */
    0x18, 0x43,             /*     orrs r0, r3          */
    0x08, 0x42,             /* 1:  tst  r0, r1          displaced */
    0x70, 0x47,             /*     bx   lr              */
    /* extra: bit (n - 1) allows message n: 19 1b 1c 1d 1f 22 28 2e 2f 34 35 3a 3b 3c 3d 3f */
    0x00, 0x00, 0x00, 0x5d, 0x82, 0x60, 0x18, 0x5e,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

/* r5: F x 100 to draw. Found in a list of marked F-numbers, it becomes the one a stop further: 3 entries on in
 * the 1/3-stop list, 1 in the 1/2-stop one. Anything else is left alone. Entries are F x 10, or F + 140. */
static const u8 k_tc_draw[120] = {
    0x11, 0x48,             /*     ldr   r0, rec                      */
    0xb0, 0xf8, 0x2b, 0x10, /*     ldrh  r1, [r0, #43]   lens ID      */
    0x48, 0xf2, 0xfe, 0x02, /*     movw  r2, #0x80fe                  */
    0x91, 0x42,             /*     cmp   r1, r2                       */
    0x19, 0xd1,             /*     bne   out                          */
    0x90, 0xf8, 0xc4, 0x11, /*     ldrb  r1, [r0, #452]  message 0x4E */
    0xc9, 0x07,             /*     lsls  r1, r1, #31                  */
    0x15, 0xd0,             /*     beq   out                          */
    0x0d, 0xa0,             /*     adr   r0, third                    */
    0x00, 0x21,             /*     movs  r1, #0                       */
    0x10, 0xf8, 0x01, 0x2b, /* 1:  ldrb  r2, [r0], #1                 */
    0x82, 0xb1,             /*     cbz   r2, out                      */
    0x0a, 0x23,             /*     movs  r3, #10                      */
    0x96, 0x2a,             /*     cmp   r2, #150                     */
    0x84, 0xbf,             /*     itt   hi                           */
    0x8c, 0x3a,             /*     subhi r2, #140                     */
    0x64, 0x23,             /*     movhi r3, #100                     */
    0x5a, 0x43,             /*     muls  r2, r3          F x 100      */
    0x41, 0xb9,             /*     cbnz  r1, 2f                       */
    0xaa, 0x42,             /*     cmp   r2, r5                       */
    0xf3, 0xd1,             /*     bne   1b                           */
    0x11, 0x46,             /*     mov   r1, r2          found: take a later entry */
    0x0f, 0xf2, 0x36, 0x03, /*     adr   r3, half                     */
    0x98, 0x42,             /*     cmp   r0, r3                       */
    0x98, 0xbf,             /*     it    ls                           */
    0x02, 0x30,             /*     addls r0, #2                       */
    0xec, 0xe7,             /*     b     1b                           */
    0x15, 0x46,             /* 2:  mov   r5, r2                       */
    0x4f, 0xf6, 0xff, 0x70, /* out: movw r0, #0xffff     displaced    */
    0x70, 0x47,             /*     bx    lr                           */
    0x70, 0x5c, 0xad, 0x01, /* rec: TC_REC_VA                         */
    /* third: f/2 to f/90 */
    0x14, 0x16, 0x19, 0x1c, 0x20, 0x23, 0x28, 0x2d, 0x32, 0x38, 0x3f, 0x47,
    0x50, 0x5a, 0x64, 0x6e, 0x82, 0x8c, 0x9c, 0x9e, 0xa0, 0xa2, 0xa5, 0xa9,
    0xac, 0xb0, 0xb4, 0xb9, 0xbf, 0xc5, 0xcc, 0xd4, 0xdd, 0xe6,
    /* half: f/2.4 to f/38, then the end */
    0x18, 0x21, 0x30, 0x43, 0x5f, 0x82, 0x9f, 0xa7, 0xb2, 0x00,
};

enum { TC_CHECK, TC_WATCH, TC_DONE };
enum { TC_UNREADABLE = -1, TC_STOCK, TC_PATCHED, TC_OTHER };
enum { TC_LENS_UNREADABLE = -1, TC_LENS_OK, TC_LENS_BUSY, TC_LENS_RESTART, TC_LENS_FILL };
/* Log and card report events. 16.. are faults; the feature then stops until it is switched off and on. */
enum {
    TC_EV_INSTALLED = 1, TC_EV_REMOVED = 2, TC_EV_RESTART = 3, TC_EV_LENS_OK = 4, TC_EV_NOT_READY = 5,
    TC_EV_FILL = 6, TC_EV_EXIF = 7, TC_EV_NO_EXIF = 8, TC_EV_SCREEN = 9, TC_EV_NO_SCREEN = 10,
    TC_EV_BUS = 16, TC_EV_IDENTITY, TC_EV_PAGE, TC_EV_CAVE, TC_EV_MSG, TC_EV_ACCEPT, TC_EV_REMOVE, TC_EV_DRAW
};

extern int tc_selected(void);
extern int ext_available(void);
extern int ext_report(const void *, u32);

static struct {
    u32 phase, installed, bad, clean, tries, restarted, filled, report_len, report_due;
    u32 exif_noted;
    u64 next;
    u8 allowed[100]; /* the CP's list as last read by tc_lens() */
    u8 lens[12]; /* code, step, attached type, lens ID, 0x4E data, allowed count, advertised 0x4E */
} tc;
static char g_tc_report[2048];
#include "lens_exif.h"
#include "lens_screen.h"

static void tc_text(const char *s) {
    while (*s && tc.report_len < sizeof g_tc_report) g_tc_report[tc.report_len++] = *s++;
}
static void tc_num(const char *key, u32 v) {
    char t[11];
    u32 n = sizeof t - 1u;
    t[n] = 0;
    do { t[--n] = "0123456789abcdef"[v & 15u]; v >>= 4; } while (v);
    tc_text(key);
    tc_text(t + n);
}
static void tc_note(u32 event, u32 detail) {
    u32 z[6] = { event, detail, tc.installed, 0, 0, 0 };
    memcpy(z + 3, tc.lens, sizeof tc.lens);
    lock_acq();
    log_append(TC_LOG, z, sizeof z);
    lock_rel();
    flush_log();
    /* Keep the newest events when the report is full. */
    if (tc.report_len + 160u > sizeof g_tc_report) tc.report_len = 0;
    if (!tc.report_len) tc_text("A1 LENS+TC v8 (hex)\r\n");
    tc_num("ms=", (u32)(clock_ns(CLOCK_MONOTONIC) / 1000000ull));
    tc_num(" event=", event);
    tc_num(" detail=", detail);
    tc_num(" patched=", tc.installed);
    tc_num(" code=", tc.lens[0]);
    tc_num(" step=", tc.lens[1]);
    tc_num(" id=", ((u32)tc.lens[4] << 8) | tc.lens[3]);
    tc_num(" m4e=", tc.lens[5]);
    tc_num(" allowed=", tc.lens[6]);
    tc_num(" adv4e=", tc.lens[7]);
    tc_text("\r\n");
    tc.report_due = 1;
}
static void tc_fail(u32 event, u32 detail) {
    tc.bad = event;
    tc.phase = TC_DONE;
    ts_set(0);
    tc_note(event, detail);
}

static int tc_site(u32 va, u32 stock, u64 fnv_s, u32 patch, u64 fnv_p) {
    if (!read_cp_ro(va & ~4095u, g_page, 4096u)) return TC_UNREADABLE;
    u32 word = load_le32(g_page + (va & 4095u));
    u64 h = fnv1a_64(g_page, 4096u);
    if (word == stock && h == fnv_s) return TC_STOCK;
    return word == patch && h == fnv_p ? TC_PATCHED : TC_OTHER;
}
static int tc_accept_site(void) {
    return tc_site(TC_ACCEPT_VA, TC_ACCEPT_STOCK, TC_ACCEPT_FNV_S, TC_ACCEPT_PATCH, TC_ACCEPT_FNV_P);
}
static int tc_msg_site(void) {
    return tc_site(TC_MSG_VA, TC_MSG_STOCK, TC_MSG_FNV_S, TC_MSG_PATCH, TC_MSG_FNV_P);
}
static int tc_draw_site(void) {
    return tc_site(TC_DRAW_VA, TC_DRAW_STOCK, TC_DRAW_FNV_S, TC_DRAW_PATCH, TC_DRAW_FNV_P);
}
/* TC_STOCK: all zero. TC_PATCHED: both routines, one after the other. */
#define TC_DRAW_CODE_VA (TC_CAVE_VA + sizeof k_tc_cave)
static int tc_cave(void) {
    u8 b[sizeof k_tc_cave + sizeof k_tc_draw];
    u32 zero = 1, same = 1;
    if (!read_cp_ro(TC_CAVE_VA, b, sizeof b)) return TC_UNREADABLE;
    for (u32 i = 0; i < sizeof b; i++) {
        if (b[i]) zero = 0;
        if (b[i] != (i < sizeof k_tc_cave ? k_tc_cave[i] : k_tc_draw[i - sizeof k_tc_cave])) same = 0;
    }
    return zero ? TC_STOCK : same ? TC_PATCHED : TC_OTHER;
}
/* One compare-and-swap, never resent. The caller checks the result by reading the page back. */
static void tc_swap(u32 va, u32 from, u32 to) {
    u32 r = 99;
    (void)uipc_cas_u32(va, from, to, &r);
}

/* Returns 1 when all sites read back as stock. Only a site that is exactly ours is changed. */
static int tc_remove_sites(void) {
    if (tc_draw_site() == TC_PATCHED) tc_swap(TC_DRAW_VA, TC_DRAW_PATCH, TC_DRAW_STOCK);
    if (tc_msg_site() == TC_PATCHED) tc_swap(TC_MSG_VA, TC_MSG_PATCH, TC_MSG_STOCK);
    if (tc_accept_site() == TC_PATCHED) tc_swap(TC_ACCEPT_VA, TC_ACCEPT_PATCH, TC_ACCEPT_STOCK);
    int msg = tc_msg_site(), draw = tc_draw_site();
    if (msg != TC_STOCK || draw != TC_STOCK || tc_accept_site() != TC_STOCK) return 0;
    if (tc_cave() == TC_PATCHED) {
        sleep_us(20000u); /* let the CP leave the routines before they are cleared */
        (void)uipc_zero_range(TC_CAVE_VA, sizeof k_tc_cave + sizeof k_tc_draw, 0);
    }
    return 1;
}

static u32 tc_install(u32 *detail) {
    if (verify_cp_identity_and_stage1(0, 0, 0) != 0) return TC_EV_IDENTITY;
    int accept = tc_accept_site(), msg = tc_msg_site(), draw = tc_draw_site(), cave = tc_cave();
    *detail = ((u32)(draw & 15) << 16) | ((u32)(accept & 15) << 8) | ((u32)(msg & 15) << 4) | (u32)(cave & 15);
    if (accept < 0 || msg < 0 || draw < 0 || cave < 0) return TC_EV_BUS;
    if (accept == TC_OTHER || msg == TC_OTHER || draw == TC_OTHER) return TC_EV_PAGE;
    if (cave == TC_OTHER || ((msg == TC_PATCHED || draw == TC_PATCHED) && cave != TC_PATCHED)) return TC_EV_CAVE;
    if (cave == TC_STOCK) {
        (void)uipc_write_buf(TC_CAVE_VA, k_tc_cave, sizeof k_tc_cave);
        (void)uipc_write_buf(TC_DRAW_CODE_VA, k_tc_draw, sizeof k_tc_draw);
        if (tc_cave() != TC_PATCHED) return TC_EV_CAVE;
    }
    if (msg == TC_STOCK) {
        tc_swap(TC_MSG_VA, TC_MSG_STOCK, TC_MSG_PATCH);
        if (tc_msg_site() != TC_PATCHED) return TC_EV_MSG;
    }
    if (draw == TC_STOCK) { /* before the lens starts, so its first values are already drawn right */
        tc_swap(TC_DRAW_VA, TC_DRAW_STOCK, TC_DRAW_PATCH);
        if (tc_draw_site() != TC_PATCHED) return TC_EV_DRAW;
    }
    if (accept == TC_STOCK) {
        tc_swap(TC_ACCEPT_VA, TC_ACCEPT_STOCK, TC_ACCEPT_PATCH);
        if (tc_accept_site() != TC_PATCHED) return TC_EV_ACCEPT;
    }
    return 0;
}

static u32 tc_extra(u32 n) {
    return n >= 1u && n <= 64u ? (k_tc_cave[24u + (n - 1u) / 8u] >> ((n - 1u) & 7u)) & 1u : 0u;
}
/* 1: the record holds what a full start fetches with messages 0x3D and 0x3F, and none of the transfers
 * that startup sets up through 0x3A and 0x3B (feature bits 8..13) apply to this lens. */
static int tc_can_fill(void) {
    u8 m3d[3], m3f[3];
    if (!read_cp_ro(TC_REC_VA + 313u, m3d, sizeof m3d) ||
        !read_cp_ro(TC_REC_VA + 377u, m3f, sizeof m3f)) return TC_LENS_UNREADABLE;
    return m3d[0] == 0x3Du && !(m3d[2] & 0x3Fu) && m3f[0] == 0x3Fu && m3f[2];
}
/* Switch on the missing entries with one write. Entries that are not ours keep the value just read. */
static u32 tc_fill(void) {
    enum { FIRST = 0x19, LAST = 0x3F };
    u32 r = 99;
    for (u32 n = FIRST; n <= LAST; n++) if (tc_extra(n)) tc.allowed[n] = 1;
    int rc = uipc_send_v4(TC_ALLOWED_VA + FIRST, tc.allowed + FIRST, LAST - FIRST + 1u, &r);
    return ((u32)(rc & 255) << 8) | (r & 255u);
}

static int tc_lens(void) {
    u8 st[12], head[12], id[2], m4e, *allowed = tc.allowed;
    memset(tc.lens, 0, sizeof tc.lens);
    if (!same30(TC_REC_PTR, TC_REC_VA)) return TC_LENS_BUSY;
    if (!read_cp_ro(TC_STARTUP_VA, st, sizeof st) || !read_cp_ro(TC_REC_VA, head, sizeof head) ||
        !read_cp_ro(TC_REC_VA + 43u, id, 2u) || !read_cp_ro(TC_REC_VA + 452u, &m4e, 1u) ||
        !read_cp_ro(TC_ALLOWED_VA, allowed, sizeof tc.allowed)) return TC_LENS_UNREADABLE;
    u32 count = 0, missing = 0;
    for (u32 n = 0; n < sizeof tc.allowed; n++) count += allowed[n] != 0;
    for (u32 n = 1; n <= 64u; n++) if (tc_extra(n)) missing += !allowed[n];
    u32 adv = (head[10] >> 5) & 1u;
    tc.lens[0] = st[0]; tc.lens[1] = st[8];
    tc.lens[3] = id[0]; tc.lens[4] = id[1];
    tc.lens[5] = m4e;   tc.lens[6] = (u8)count; tc.lens[7] = (u8)adv;
    int refused = adv && (m4e & 1u);
    /* Running states: 6 and 7 in live view, 9 in USB mode. */
    if (st[0] == 6u || st[0] == 7u || st[0] == 9u) {
        if (!refused || !missing) return TC_LENS_OK;
        int fill = tc.filled ? 0 : tc_can_fill();
        return fill < 0 ? TC_LENS_UNREADABLE : fill ? TC_LENS_FILL : TC_LENS_RESTART;
    }
    if (st[0] == 20u) return refused && st[8] == 34u ? TC_LENS_RESTART : TC_LENS_BUSY;
    return TC_LENS_BUSY;
}

/* Is a third-party lens running on an SEL14TC right now? Tells lens_exif.h and lens_screen.h. Also returns that. */
#define TC_SEL14TC_ID 0x80FEu
static int tc_converter(void) {
    u8 code, head[12], id[2], m4e, spec[6];
    int yes = same30(TC_REC_PTR, TC_REC_VA) && read_cp_ro(TC_STARTUP_VA, &code, 1u) &&
              read_cp_ro(TC_REC_VA, head, sizeof head) && read_cp_ro(TC_REC_VA + 43u, id, sizeof id) &&
              read_cp_ro(TC_REC_VA + 452u, &m4e, 1u) && read_cp_ro(TC_REC_VA + 85u, spec, sizeof spec) &&
              (code == 6u || code == 7u) && (head[10] & 0x20u) && (m4e & 1u) &&
              (((u32)id[1] << 8) | id[0]) == TC_SEL14TC_ID;
    tx_set(yes ? spec : 0);
    ts_set(tx.lens ? tx.apertures : 0);
    return yes;
}

/* The AI thread may own the bus. Close it only if this call opened it and nobody else needs it. */
static int tc_bus_open(u64 now, int *opened) {
    *opened = !ubus_dma_is_ready();
    return cp_dma_setup() && uipc_setup(now);
}
static void tc_bus_close(int opened) {
    if (opened && !uai_needs_dma_bus()) cp_dma_teardown();
}

/* Before USB, plugin exit, and for Off. */
__attribute__((noinline,used)) static void tc_stop(void) {
    tx_unhook();
    ts_unhook();
    if (!tc.installed) return;
    int opened;
    if (!tc_bus_open(clock_ns(CLOCK_MONOTONIC), &opened)) {
        tc_bus_close(opened);
        tc_fail(TC_EV_BUS, 1);
        return;
    }
    if (tc_remove_sites()) {
        tc.installed = 0;
        tc.phase = TC_CHECK;
        tc_note(TC_EV_REMOVED, 0);
    } else {
        tc_fail(TC_EV_REMOVE, 0);
    }
    tc_bus_close(opened);
}

/* After a wake. No CP access here: the next idle poll reads what is really loaded. */
__attribute__((noinline,used)) static void tc_wake(void) {
    tx_set(0);
    if (tc.bad) return;
    tc.phase = TC_CHECK;
    tc.clean = 0;
}

#ifdef LENS_LIVE_LOG
#include "lens_live.h"
#endif

__attribute__((noinline,used)) static void tc_poll(u32 keys, u32 rej, u64 now) {
    /* power, USB, mode change, playback, magnifier, menu or other screen, recording, shooting, CP fault */
    const u32 busy = (1u<<1)|(1u<<2)|(1u<<5)|(1u<<6)|(1u<<7)|(1u<<8)|(1u<<9)|(1u<<14)|(1u<<15);
    int want = tc_selected();
#ifdef LENS_LIVE_LOG
    static u64 tl_next;
    if (keys || (rej & (1u << 14))) tl.armed = 1;
#endif
    u32 mode = rd_prop_u32(PROP_SYSTEM_MODE_RVA);
    if (!want && !tc.installed) {
        tc.bad = tc.tries = 0;
        tc.phase = TC_CHECK;
        if (!tc.report_due) return;
    }
    /* Off must still work after a pre-capture fault (bit 15). */
    if (keys || (rej & (want ? busy : busy & ~(1u << 15))) || (mode != 2u && mode != 3u) ||
        rd_prop_u32(PROP_EE_STATUS_RVA) != 1u) { tc.clean = 0; return; }
    if (++tc.clean < 50u || (now < tc.next && (want || !tc.installed))) return; /* about 0.5 s idle */
#ifdef LENS_LIVE_LOG
    if (now >= tl_next) { tl_next = now + 2000000000ull; tl_save(); }
#endif
    /* The card write can wait until the lens is ready. */
    if (tc.report_due && (tc.phase == TC_DONE || !tc.installed)) {
        tc.next = now + 500000000ull;
        if (ext_report(g_tc_report, tc.report_len) >= 0) {
            tc.report_due = 0; /* one attempt: a full or locked card must not cause retries */
            return;
        }
    }
    if (tc.bad) return;
    if (!want) { tc_stop(); return; }
    if (tc.installed && !ts.tried) { /* before the lens starts, to see its first values */
        u32 why = ts_hook();
        ts.tried = 1;
        tc_note(why ? TC_EV_NO_SCREEN : TC_EV_SCREEN, why);
    }
    if (tc.phase == TC_DONE) {
        /* Every one or two seconds while idle, so a lens change is noticed before the next photo. */
        int mine;
        if (!tc_bus_open(now, &mine)) { tx_set(0); tc_bus_close(mine); tc.next = now + 2000000000ull; return; }
        int yes = tc_converter();
#ifdef LENS_LIVE_LOG
        tc.next = now + 500000000ull;
#else
        tc.next = now + (yes ? 1000000000ull : 2000000000ull);
#endif
#ifdef LENS_LIVE_LOG
        if (tl.armed && tl.started) tl_capture(); /* the file header goes first */
#endif
        tc_bus_close(mine);
        if (yes && !tx.hooked && !tx.failed) {
            tx.failed = tx_hook();
            tc_note(tx.failed ? TC_EV_NO_EXIF : TC_EV_EXIF, tx.failed);
        }
        u32 done = __atomic_load_n(&tx.corrected, __ATOMIC_RELAXED), seen = __atomic_load_n(&tx.seen, __ATOMIC_RELAXED);
        if (seen && !tc.exif_noted) { /* the first photo shows whether it works */
            tc.exif_noted = 1;
            /* photos seen, corrected, maker notes corrected, why the last maker note was not */
            tc_note(TC_EV_EXIF, (seen & 255u) << 24 | (done & 255u) << 16 | (tx.maker & 255u) << 8 | (tx.maker_why & 255u));
        }
        return;
    }

    int opened;
    tc.next = now + 500000000ull;
    if (!tc_bus_open(now, &opened)) {
        tc_bus_close(opened);
        if (++tc.tries >= 4u) tc_fail(TC_EV_BUS, 0);
        return;
    }
    if (tc.phase == TC_CHECK) {
        u32 detail = 0, rc = tc_install(&detail);
        if (rc) {
            if (rc >= TC_EV_MSG || rc == TC_EV_CAVE) detail |= tc_remove_sites() ? 0x1000u : 0x2000u;
            tc.installed = 0;
            tc_fail(rc, detail);
        } else {
            tc.installed = 1;
            tc.phase = TC_WATCH;
            tc.tries = tc.restarted = tc.filled = 0;
            tc.next = now; /* see to the lens on the next tick */
            (void)tc_lens(); /* for the report */
            tc_note(TC_EV_INSTALLED, detail);
        }
    } else {
        int lens = tc_lens();
        if (lens == TC_LENS_OK) {
            tc.phase = TC_DONE;
            tc_note(TC_EV_LENS_OK, tc.restarted);
        } else if (lens == TC_LENS_FILL) {
            /* Once. The next poll reads the list back; if entries are still missing, it restarts. */
            tc.filled = 1;
            tc_note(TC_EV_FILL, tc_fill());
        } else if (lens == TC_LENS_RESTART && !tc.restarted) {
            const u8 one = 1;
            u32 r = 99;
            tc.restarted = 1;
            tc.tries = 0;
            int rc = uipc_send_v4(TC_RESTART_VA, &one, 1u, &r);
            tc_note(TC_EV_RESTART, ((u32)(rc & 255) << 8) | (r & 255u));
        } else if (++tc.tries >= 20u) {
            /* About 10 s. No second restart: refitting the lens has the same effect. */
            tc.phase = TC_DONE;
            tc_note(TC_EV_NOT_READY, tc.restarted);
        }
    }
    tc_bus_close(opened);
}
