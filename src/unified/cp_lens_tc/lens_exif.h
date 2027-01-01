/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * EXIF for a third-party lens on a Sony SEL14TC. Included by lens_tc.h.
 *
 * With a Sony lens the converter itself changes the focal length, the apertures and the lens name that the
 * camera reads. With a third-party lens it does not, so photos say 300mm f/4 instead of 420mm f/5.6.
 *
 * libmpr.so writes the files. For every JPEG, HEIF and RAW it calls _make_add_if_t() through one pointer in
 * its .got.plt, and that function returns a record whose first member points at this photo's ExifSrcArea:
 * 32-bit values, rationals as two words, 0xFFFFFFFF for "not available". This changes those values just
 * after Sony's function has filled them in, before the tags are built. Nothing here reaches the CP, so
 * exposure, autofocus and stabilization cannot be affected.
 *
 * A photo is changed only if tc_poll() last saw this converter with a third-party lens, and only if the
 * photo still has that lens's own focal range and apertures. So nothing can be corrected twice, for example
 * when a RAW and a JPEG share one area, and a photo from another lens is left alone.
 *
 * ExifSrcArea is shared memory that libmpr.so maps with O_SYNC, so it may be device memory, where an
 * unaligned access faults. TxWord is volatile to keep every access a single aligned 32-bit one: otherwise
 * the compiler may join two neighbouring words into one 64-bit access.
 */
#define TX_FN_RVA     0x000E2AE0u
#define TX_SLOT_RVA   0x002FE6D8u
#define TX_LAZY_RVA   0x0007A930u /* slot value until the first photo: the PLT resolver stub */
#define TX_NONE       0xFFFFFFFFu
#define TX_NAME_MAX   63u         /* libmpr.so reads at most this much of the lens name */

enum { /* word index in ExifSrcArea */
    TX_FNUMBER = 3, TX_MAX_APERTURE = 15, TX_FOCAL = 20, TX_FOCAL35 = 34,
    TX_MIN_FOCAL = 39, TX_MAX_FOCAL = 41, TX_MIN_APERTURE = 43, TX_TELE_APERTURE = 45
};
typedef volatile u32 TxWord;
typedef volatile u8 TxByte;
typedef struct { u32 size, pad; TxByte *data; } TxBlock;
typedef struct {
    TxWord *exif;
    void *pad[2];
    u32 name_len, pad2;
    const char *name;
    u32 count_size, offset_base; /* how to read the tag lists in maker[] */
    TxBlock maker[3];            /* Sony's maker note, as tag lists in 0 and 2; 1 is something else */
} TxRecord;
_Static_assert(__builtin_offsetof(TxRecord, name) == 0x20 && __builtin_offsetof(TxRecord, maker) == 0x30, "record layout");

typedef u64 (*tx_make_fn)(void *, u32, void *, void *, void *, void *, void *, u32,
                          u32, TxRecord *, void *, void *, void *);
static struct {
    u64 base;
    tx_make_fn stock;
    u32 hooked, failed;
    u32 lens;            /* 0: do not correct. Otherwise min mm << 16 | max mm */
    u32 apertures;       /* widest at each end, F x 10: min end << 16 | max end */
    u32 seen, corrected; /* photos written while a lens was set, and how many were changed */
    u32 maker, maker_why; /* maker notes changed, and why the last one was not */
} tx;

/* Marked F-numbers x 10, in 1/3 and 1/2 stops. */
static const u16 k_tx_third[] = {
    10, 11, 12, 14, 16, 18, 20, 22, 25, 28, 32, 35, 40, 45,
    50, 56, 63, 71, 80, 90, 100, 110, 130, 140, 160, 180, 200, 220,
    250, 290, 320, 360, 400, 450, 510, 570, 640, 720, 810, 900
};
static const u16 k_tx_half[] = {
    10, 12, 14, 17, 20, 24, 28, 33, 40, 48, 56, 67, 80, 95,
    110, 130, 160, 190, 220, 270, 320, 380, 450, 540, 640, 760, 900
};
/* APEX aperture value x 256 of each 1/3-stop F-number. f/4.5, f/5.6 and f/6.3 as Sony writes them. */
static const u16 k_tx_av[] = {
    0, 70, 135, 249, 347, 434, 512, 582, 677, 761, 859, 925, 1024, 1110,
    1189, 1272, 1360, 1448, 1536, 1623, 1701, 1771, 1895, 1949, 2048, 2135, 2213, 2283,
    2378, 2487, 2560, 2647, 2725, 2812, 2904, 2986, 3072, 3159, 3246, 3324
};
#define TX_COUNT(a) (sizeof(a) / sizeof *(a))

/* One stop down. 1.4x costs exactly that. */
static u32 tx_fnumber(u32 f) {
    for (u32 i = 0; i + 3u < TX_COUNT(k_tx_third); i++) if (k_tx_third[i] == f) return k_tx_third[i + 3u];
    for (u32 i = 0; i + 2u < TX_COUNT(k_tx_half); i++) if (k_tx_half[i] == f) return k_tx_half[i + 2u];
    return (f * 1414u + 500u) / 1000u;
}
/* Rational F-number. Denominators other than 10 are not marked values, so only scale them. */
static void tx_scale_f(TxWord *r) {
    u32 num = r[0], den = r[1];
    if (num == TX_NONE || den == TX_NONE || num > 1000000u || !den) return;
    r[0] = den == 10u ? tx_fnumber(num) : (num * 1414u + 500u) / 1000u;
}
static u32 tx_mm(u32 v) { return v == TX_NONE || v > 1000000u ? v : (v * 7u + 2u) / 5u; }

static int tx_is(const TxWord *r, u32 value, u32 scale) { /* r == value / scale */
    u32 num = r[0], den = r[1];
    return den && num <= 1000000u && den <= 1000u && num * scale == value * den;
}
static u32 tx_apply(TxWord *e, u32 lens, u32 apertures) {
    if (!lens || !tx_is(e + TX_MIN_FOCAL, lens >> 16, 1u) || !tx_is(e + TX_MAX_FOCAL, lens & 0xFFFFu, 1u) ||
        !tx_is(e + TX_MIN_APERTURE, apertures >> 16, 10u) ||
        !tx_is(e + TX_TELE_APERTURE, apertures & 0xFFFFu, 10u)) return 0;
    e[TX_MIN_FOCAL] = tx_mm(e[TX_MIN_FOCAL]);
    e[TX_MAX_FOCAL] = tx_mm(e[TX_MAX_FOCAL]);
    e[TX_FOCAL] = tx_mm(e[TX_FOCAL]);
    e[TX_FOCAL35] = tx_mm(e[TX_FOCAL35]);
    tx_scale_f(e + TX_MIN_APERTURE);
    tx_scale_f(e + TX_TELE_APERTURE);
    tx_scale_f(e + TX_FNUMBER);
    if (e[TX_MAX_APERTURE + 1] == 256u && e[TX_MAX_APERTURE] < 0x1000u) {
        u32 av = e[TX_MAX_APERTURE] + 256u;
        for (u32 i = 0; i < TX_COUNT(k_tx_av); i++)
            if (av <= k_tx_av[i] + 12u && k_tx_av[i] <= av + 12u) { av = k_tx_av[i]; break; }
        e[TX_MAX_APERTURE] = av;
    }
    return 1;
}
/* Same suffix as with Sony lenses. The record only keeps a pointer, so the text must stay in place:
 * one slot per lens name, never reused for another. */
static void tx_name(TxRecord *r) {
    static const char suffix[] = " + 1.4X Teleconverter";
    static char names[4][TX_NAME_MAX + 1u];
    static u32 state[4]; /* 0 free, 1 being written, 2 ready */
    char text[TX_NAME_MAX + 1u];
    u32 n = 0, k = 0;
    if (!r->name_len || !r->name) return;
    const volatile char *from = r->name; /* may be in the same memory: byte by byte */
    while (n < TX_NAME_MAX && (text[n] = from[n])) n++;
    if (!n || n + sizeof suffix > sizeof text) return;
    while (k < sizeof suffix) text[n++] = suffix[k++];
    while (n < sizeof text) text[n++] = 0;
    for (u32 i = 0; i < 4u; i++) {
        u32 was = 0;
        if (__atomic_compare_exchange_n(&state[i], &was, 1u, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            memcpy(names[i], text, sizeof text);
            __atomic_store_n(&state[i], 2u, __ATOMIC_RELEASE);
            was = 2u;
        }
        if (was != 2u) continue;
        u32 same = 1;
        for (k = 0; k < sizeof text; k++) if (names[i][k] != text[k]) same = 0;
        if (same) { r->name = names[i]; return; }
    }
}
/* ---- Sony's maker note ----
 *
 * It repeats the lens values, and some software trusts it over the standard tags: with 300mm here and 420mm
 * there, ExifTool reports a 1.4x crop sensor. A Sony lens on the converter has corrected values in both.
 * Tags 0x9416 and 0x9050 are ciphered byte by byte: c = p^3 mod 249, and 249 to 255 stay as they are. */
#define TX_ID 0x80FEu /* SEL14TC with a third-party lens */

static u32 tx_le(const TxByte *p, u32 n) { u32 v = 0; while (n--) v = v << 8 | p[n]; return v; }
static u8 tx_cipher(u32 p) { return (u8)(p < 249u ? p * p % 249u * p % 249u : p); }
static u32 tx_get(const TxByte *p) { /* ciphered 16-bit value */
    u32 v = 0;
    for (u32 i = 2; i--; ) { u32 c = p[i], b = 0; while (b < 255u && tx_cipher(b) != c) b++; v = v << 8 | b; }
    return v;
}
static void tx_put(TxByte *p, u32 v) { p[0] = tx_cipher(v & 255u); p[1] = tx_cipher(v >> 8 & 255u); }

/* The data of a tag. The size is part of the match, so a different layout is not found. */
static TxByte *tx_tag(const TxRecord *r, u32 tag, u32 size) {
    u32 head = r->count_size == 4u ? 4u : 2u;
    for (u32 k = 0; k < 3u; k += 2u) {
        const TxBlock *b = &r->maker[k];
        if (!b->data || b->size < head) continue;
        u32 n = tx_le(b->data, head);
        if (n > 512u || head + 12u * n > b->size) continue;
        for (u32 i = 0; i < n; i++) {
            const TxByte *e = b->data + head + 12u * i;
            if (tx_le(e, 2) != tag || tx_le(e + 4, 4) != size) continue;
            u32 at = tx_le(e + 8, 4) - r->offset_base;
            if (at <= b->size && size <= b->size - at) return b->data + at;
        }
    }
    return 0;
}
static u32 tx_bcd(const TxByte *p) { return (p[0] >> 4) * 1000u + (p[0] & 15u) * 100u + (p[1] >> 4) * 10u + (p[1] & 15u); }
static void tx_to_bcd(TxByte *p, u32 v) { p[0] = (u8)(v / 1000u % 10u << 4 | v / 100u % 10u); p[1] = (u8)(v / 10u % 10u << 4 | v % 10u); }
static u8 tx_f_byte(u32 f) { return (u8)(f / 10u << 4 | f % 10u); } /* F x 10; the whole part is hex, so f/11 is B0 */

/* Returns 0 if changed, or why not. A RAW and a HEIF or JPEG of one photo share 0x9416 and 0x9050, but each
 * has its own 0xB02A. So each part is checked by itself, and the shared part may already be done. */
static u32 tx_maker(const TxRecord *r, u32 lens, u32 apertures) {
    static const u8 focal[] = { 0x71, 0x75, 0x73 }; /* current, longest, shortest: mm x 10. The last marks it done */
    TxByte *spec = tx_tag(r, 0xB02Au, 8u), *a = tx_tag(r, 0x9416u, 4416u), *c = tx_tag(r, 0x9050u, 256u);
    if (!spec || !a || !c) return 1;
    if (tx_get(a + 0x4B) != TX_ID) return 2;
    if (tx_bcd(spec + 1) != lens >> 16 || tx_bcd(spec + 3) != (lens & 0xFFFFu) ||
        spec[5] != tx_f_byte(apertures >> 16) || spec[6] != tx_f_byte(apertures & 0xFFFFu)) return 3;
    u32 min = (lens >> 16) * 10u, max = (lens & 0xFFFFu) * 10u, now_min = tx_get(a + 0x73), now_max = tx_get(a + 0x75);
    if (now_min == min && now_max == max) {
        /* set, widest, set, set: 1/256 EV. Sony's own lenses differ by 250 with the converter, not 256. */
        TxByte *f[] = { a + 0x10, a + 0x12, c + 0x48, c + 0x68 };
        for (u32 i = 0; i < TX_COUNT(f); i++) {
            u32 v = tx_get(f[i]);
            if (v >= 0x1000u && v < 0x2000u) tx_put(f[i], v + 250u);
        }
        for (u32 i = 0; i < TX_COUNT(focal); i++) tx_put(a + focal[i], tx_mm(tx_get(a + focal[i])));
    } else if (now_min != tx_mm(min) || now_max != tx_mm(max)) return 4;
    tx_to_bcd(spec + 1, tx_mm(lens >> 16));
    tx_to_bcd(spec + 3, tx_mm(lens & 0xFFFFu));
    spec[5] = tx_f_byte(tx_fnumber(apertures >> 16));
    spec[6] = tx_f_byte(tx_fnumber(apertures & 0xFFFFu));
    return 0;
}
/* Runs on Sony's file writer threads. No card, log or CP access. */
static u64 tx_make(void *a, u32 type, void *jpg, void *raw, void *hif, void *param, void *g, u32 h,
                   u32 i, TxRecord *record, void *k, void *l, void *m) {
    TxWord *before = record ? record->exif : 0;
    if (record) record->exif = 0;
    u64 rc = tx.stock(a, type, jpg, raw, hif, param, g, h, i, record, k, l, m);
    if (!record) return rc;
    if (!record->exif) { record->exif = before; return rc; } /* Sony's function gave up early */
    u32 lens = __atomic_load_n(&tx.lens, __ATOMIC_ACQUIRE);
    if (!lens || ((u64)record->exif & 3u)) return rc;
    __atomic_add_fetch(&tx.seen, 1u, __ATOMIC_RELAXED);
    u32 min = record->exif[TX_MIN_FOCAL], apertures = __atomic_load_n(&tx.apertures, __ATOMIC_ACQUIRE);
    u32 why = tx_maker(record, lens, apertures);
    if (why) __atomic_store_n(&tx.maker_why, why, __ATOMIC_RELAXED);
    else __atomic_add_fetch(&tx.maker, 1u, __ATOMIC_RELAXED);
    if (tx_apply(record->exif, lens, apertures)) {
        __atomic_add_fetch(&tx.corrected, 1u, __ATOMIC_RELAXED);
        tx_name(record);
    } else if (min != TX_NONE && tx_is(record->exif + TX_MIN_FOCAL, tx_mm((lens >> 16) * 10u), 10u) &&
               tx_is(record->exif + TX_MAX_FOCAL, tx_mm((lens & 0xFFFFu) * 10u), 10u)) {
        tx_name(record); /* second file of the same photo: values already done, the name is per file */
    }
    return rc;
}

/* spec: the lens record's range and apertures in BCD, high byte first: mm, mm, F x 10, F x 10. */
static void tx_set(const u8 *spec) {
    u32 lens = 0, ap = 0;
    if (spec) {
        u32 good = 1;
        for (u32 i = 0; i < 6u; i++) if ((spec[i] >> 4) > 9u || (spec[i] & 15u) > 9u) good = 0;
        lens = tx_bcd(spec) << 16 | tx_bcd(spec + 2);
        ap = ((spec[4] >> 4) * 10u + (spec[4] & 15u)) << 16 | ((spec[5] >> 4) * 10u + (spec[5] & 15u));
        if (!good || !(lens >> 16) || !(lens & 0xFFFFu) || !(ap >> 16) || !(ap & 0xFFFFu)) lens = 0;
    }
    if (lens && lens == tx.lens && ap == tx.apertures) return;
    __atomic_store_n(&tx.lens, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&tx.apertures, ap, __ATOMIC_RELEASE);
    __atomic_store_n(&tx.lens, lens, __ATOMIC_RELEASE);
}

/* Returns 0, or why the hook was not placed. Checks the function, its offset and the pointer first. */
static u32 tx_hook(void) {
    static const u32 head[] = { 0xA9A17BFDu, 0x910003FDu, 0xA9046BF9u, 0x910523B9u };
    struct dl_info di;
    if (tx.hooked) return 0;
    void *fn = dlsym(RTLD_DEFAULT,
        "_ZN3mpr11stillrecord14_make_add_if_tEPKNS_18recordStillInParamENS_9StillTypeEPN9DefStruct7JpgInfoE"
        "PNS5_7RawInfoEPNS5_7HifInfoEPNS_18recordStillParam_tEPhbbPN5still8add_if_tEPNS0_13sidb_update_tEP10dmm_munmapPc");
    if (!fn) return 1;
    memset(&di, 0, sizeof di);
    if (!dladdr(fn, &di) || (u64)fn - (u64)di.base != TX_FN_RVA) return 2;
    for (u32 i = 0; i < TX_COUNT(head); i++) if (load_u32((const u8 *)fn + 4u * i) != head[i]) return 3;
    tx.base = (u64)di.base;
    tx.stock = (tx_make_fn)fn;
    u64 *slot = (u64 *)(tx.base + TX_SLOT_RVA), cur = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
    if (cur != (u64)fn && cur != tx.base + TX_LAZY_RVA) return 4;
    if (!__atomic_compare_exchange_n(slot, &cur, (u64)tx_make, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return 5;
    tx.hooked = 1;
    return 0;
}
static void tx_unhook(void) {
    u64 cur = (u64)tx_make;
    tx_set(0);
    if (!tx.hooked) return;
    /* A call already in tx_make still finishes there: the plugin is never unmapped. */
    if (__atomic_compare_exchange_n((u64 *)(tx.base + TX_SLOT_RVA), &cur, (u64)tx.stock, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) tx.hooked = 0;
}
