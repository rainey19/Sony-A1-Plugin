/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Aperture in the camera app for a third-party lens on a Sony SEL14TC. Included by lens_tc.h. The app keeps its
 * own copy, for example for its menus; the number in live view is drawn by the CP, see k_tc_draw in lens_tc.h.
 *
 * The CP sends the F-number and its limits to appFw.so as event 0x201B, in F x 100. One loop there receives
 * it, calls osal_msg_size() and then queues a small notification for the screen. This redirects that one
 * pointer and changes the three values the loop is about to use. With a Sony lens the converter has already
 * changed them. Nothing here reaches the CP, so the aperture itself stays as it was set.
 *
 * Events only come when the aperture changes, and the first ones come before tc_poll() has identified the
 * converter. So the last values from the CP are kept, and ts_set() queues the same notification again when
 * the answer changes. That answer is kept over a power switch, so the screen does not start with the wrong
 * value; an event whose widest aperture is not this lens's own is left alone.
 */
#define TS_SLOT_RVA 0x0509FB40u /* osal_msg_size in appFw.so's .got.plt */
#define TS_LAZY_RVA 0x01360FE0u /* slot value until its first use */
#define TS_CALL_RVA 0x02EF79A4u /* the call in the event loop */
#define TS_NEW_RVA  0x028E57A0u /* notification memory: void *(u64 size) */
#define TS_SEND_RVA 0x028E5BECu /* queue it for the screen thread, which also frees it */
#define TS_NOW_RVA  0x0243DE60u /* u16 *(void): F-number on screen */
#define TS_MIN_RVA  0x0243DE88u /* the same for the widest and the smallest aperture */
#define TS_MAX_RVA  0x0243DEB0u
#define TS_EVENT    0x201Bu
#define TS_NOTIFY   0x8Eu

typedef struct { _Alignas(8) u16 now; u16 min, max, pad; } TsF; /* F x 100; now is 0 until known */
static struct {
    u64 back; /* return address of the call in the event loop */
    u32 (*stock)(const void *);
    u32 hooked, tried;
    u32 apertures; /* 0: do not correct. Otherwise as tx.apertures */
    TsF raw;       /* last values from the CP */
} ts;

static void *ts_fn(u32 rva) { return (void *)(g_env.appfw_base + rva); }
static u16 ts_stop(u16 f) { return f >= 100u && f <= 9000u ? (u16)(tx_fnumber(f / 10u) * 10u) : f; }
static TsF ts_shown(TsF f) {
    u32 ap = __atomic_load_n(&ts.apertures, __ATOMIC_ACQUIRE), a = (ap >> 16) * 10u, b = (ap & 0xFFFFu) * 10u;
    if (!ap || f.min < (a < b ? a : b) || f.min > (a < b ? b : a)) return f;
    f.now = ts_stop(f.now); f.min = ts_stop(f.min); f.max = ts_stop(f.max);
    return f;
}
/* Runs on Sony's event thread, once per event. The loop owns the message and frees it afterwards. */
__attribute__((noinline)) static u32 ts_size(const void *msg) {
    u64 back = (u64)__builtin_return_address(0);
    u32 size = ts.stock(msg);
    u16 *m = (u16 *)msg;
    if (back != ts.back || !m || size < 20u || m[1] != TS_EVENT) return size;
    TsF f = { m[4], m[7], m[8], 0 };
    __atomic_store(&ts.raw, &f, __ATOMIC_SEQ_CST);
    f = ts_shown(f);
    m[4] = f.now; m[7] = f.min; m[8] = f.max;
    return size;
}
/* Correct for a lens with these apertures, or stop with 0, and update the screen. */
static void ts_set(u32 apertures) {
    if (!ts.hooked || ts.apertures == apertures) return;
    __atomic_store_n(&ts.apertures, apertures, __ATOMIC_SEQ_CST);
    for (u32 i = 0; i < 3u; i++) { /* again if an event came in meanwhile, so that the newest is last */
        TsF raw, f, after;
        __atomic_load(&ts.raw, &raw, __ATOMIC_SEQ_CST);
        if (!raw.min) return;
        u16 *n = ((u16 *(*)(u64))ts_fn(TS_NEW_RVA))(12u);
        if (!n) return;
        f = ts_shown(raw);
        n[0] = TS_NOTIFY; n[1] = 0; n[2] = f.now; n[3] = f.min; n[4] = f.max;
        ((void (*)(void *))ts_fn(TS_SEND_RVA))(n);
        __atomic_load(&ts.raw, &after, __ATOMIC_SEQ_CST);
        if (after.now == raw.now && after.min == raw.min && after.max == raw.max) return;
    }
}
/* Returns 0, or why not: 1 no symbol, 2 other code, 3 unexpected pointer, 4 write failed. */
static u32 ts_hook(void) {
    static const struct { u32 rva, word; } code[] = {
        { TS_CALL_RVA, 0x9791AB37u }, { TS_CALL_RVA + 4u, 0x93407C02u },
        { TS_NEW_RVA, 0xAA0003E1u },  { TS_NEW_RVA + 4u, 0x90029780u },
        { TS_SEND_RVA, 0xA9BA7BFDu }, { TS_SEND_RVA + 12u, 0xAA0003F6u },
        { TS_NOW_RVA + 12u, 0x9134E000u }, { TS_MIN_RVA + 12u, 0x91354000u }, { TS_MAX_RVA + 12u, 0x9135A000u },
    };
    const u64 base = g_env.appfw_base;
    if (ts.hooked) return 0;
    void *fn = dlsym(RTLD_DEFAULT, "osal_msg_size");
    if (!base || !fn) return 1;
    for (u32 i = 0; i < TX_COUNT(code); i++) if (load_u32((const u8 *)base + code[i].rva) != code[i].word) return 2;
    u64 *slot = (u64 *)(base + TS_SLOT_RVA), cur = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
    if (cur != (u64)fn && cur != base + TS_LAZY_RVA) return 3;
    ts.stock = (u32 (*)(const void *))fn;
    ts.back = base + TS_CALL_RVA + 4u;
    ts.apertures = 0;
    /* The screen still has the CP's values, and the next event may be a long time away. */
    TsF f = { *((u16 *(*)(void))ts_fn(TS_NOW_RVA))(), *((u16 *(*)(void))ts_fn(TS_MIN_RVA))(),
              *((u16 *(*)(void))ts_fn(TS_MAX_RVA))(), 0 };
    __atomic_store(&ts.raw, &f, __ATOMIC_SEQ_CST);
    if (!__atomic_compare_exchange_n(slot, &cur, (u64)ts_size, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return 4;
    ts.hooked = 1;
    return 0;
}
static void ts_unhook(void) {
    u64 cur = (u64)ts_size;
    ts_set(0);
    if (ts.hooked && __atomic_compare_exchange_n((u64 *)(g_env.appfw_base + TS_SLOT_RVA), &cur, (u64)ts.stock, 0,
                                                 __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) ts.hooked = ts.tried = 0;
}
