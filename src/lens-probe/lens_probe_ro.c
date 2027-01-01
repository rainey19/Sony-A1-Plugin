/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ILCE-1 (gen-1) 4.00 lens / teleconverter diagnostic probe (v1), read-only.
 *
 * Copies the CP's lens record and lens-startup state to a tmpfs receipt so that a rejected lens
 * can be compared with an accepted one. Decode with tools/decode_lens_probe.py.
 *
 *   - CP access is sen_dma_transfer direction 0 (CP -> AP) only: no UIPC, no CP writes.
 *   - No flash device is opened. The only file created is RECEIPT_PATH in tmpfs.
 *   - All addresses are fixed. The lens record pointer is recorded, never followed.
 *   - The 4.00 CP identity pages must match before any lens state is read.
 *
 * DMA setup and read_cp_ro follow src/stage1/stage1_verify_live.c.
 */
typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;
typedef long i64;

enum {
    SYS_openat    = 56,
    SYS_close     = 57,
    SYS_write     = 64,
    SYS_nanosleep = 101,
    SYS_clock_get = 113,
    SYS_munmap    = 215,
    SYS_mmap      = 222,
    AT_FDCWD      = -100,
    O_WRONLY      = 1,
    O_CREAT       = 0100,
    O_TRUNC       = 01000,
    A64_O_RDWR_SYNC = 0x101002,
};

#define RECEIPT_PATH "/tmp_wbshd/a1-lens-probe.bin"

/* Receipt (little-endian). Keep in step with tools/decode_lens_probe.py:
 *   header  : magic[8], u32 version, u32 status, u32 region_count, u32 sample_count
 *   regions : region_count * { u32 va, u32 len }
 *   samples : sample_count * { u64 monotonic_us, u32 ok_mask, u32 zero, region bytes... }
 */
#define PROBE_VERSION 1u
#define SAMPLES       8u
#define SAMPLE_GAP_US 100000u

enum {
    ST_OK = 0,
    ST_NO_SYMBOLS = 1,
    ST_DMM_ALLOC = 2,
    ST_DEVMEM = 3,
    ST_MMAP = 4,
    ST_IDENTITY = 5,
};

static const struct { u32 va, len; } k_regions[] = {
    { 0x01AD5C70u, 640u }, /* lens record */
    { 0x01486C20u,  32u }, /* +12: pointer to the lens record */
    { 0x01486A00u,  64u }, /* +0: second pointer, +16: attach state, +32: lens class */
    { 0x0148700Cu, 160u }, /* lens startup state machine */
    { 0x0156E940u,  80u }, /* +32: lens error byte */
    { 0x010BC9E4u,  16u }, /* body-side version pair compared with record +444/+445 */
    { 0x0123CF98u, 100u }, /* one byte per message number: nonzero if the CP may send it */
    { 0x0011C000u, 4096u }, /* counts kept by lens-tc's recorder; all zero without it */
    { 0x003AE68Cu,   4u }, /* the four code words lens-tc can change */
    { 0x009894E4u,   4u },
    { 0x00941B68u,   4u },
    { 0x0098AB64u,   4u },
};
#define REGIONS (sizeof(k_regions) / sizeof(k_regions[0]))

/* FNV-1a 64 of stock 4.00 CP pages; same pages and values as PRECAP_ID_FNVS in unified/build.py */
static const struct { u32 va; u64 fnv; } k_identity[] = {
    { 0x00128000u, 0xA68749C8F596278Full },
    { 0x00256000u, 0x4CC378400B453B96ull },
    { 0x00348000u, 0xA37A80FE8195951Bull },
    { 0x00897000u, 0x8D948E293C21ECE9ull },
};

extern void *dlsym(void *handle, const char *symbol);
#define RTLD_DEFAULT ((void *)0)

typedef u64  (*dmm_alloc_fn)(u32 size, u32 *out_handle);
typedef void (*dmm_free_fn)(u32 handle);
typedef u32  (*sen_dma_fn)(u32 dir, u64 cp_addr, u64 ap_phys, u32 size);

static u8  g_out[65536];
static u32 g_len;
static u8  g_page[4096] __attribute__((aligned(64)));

static dmm_alloc_fn g_alloc;
static dmm_free_fn  g_free;
static sen_dma_fn   g_dma;
static u64 g_phys, g_map_base, g_map_len, g_mapped;
static u32 g_handle;

static inline i64 sc6(i64 n, i64 a0, i64 a1, i64 a2, i64 a3, i64 a4, i64 a5) {
    register i64 x0 __asm__("x0") = a0;
    register i64 x1 __asm__("x1") = a1;
    register i64 x2 __asm__("x2") = a2;
    register i64 x3 __asm__("x3") = a3;
    register i64 x4 __asm__("x4") = a4;
    register i64 x5 __asm__("x5") = a5;
    register i64 x8 __asm__("x8") = n;
    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x8)
                     : "memory", "cc");
    return x0;
}

static void put_u8(u8 v) {
    if (g_len < sizeof(g_out)) g_out[g_len++] = v;
}

static void put_u32(u32 v) {
    for (u32 i = 0; i < 4u; ++i) put_u8((u8)(v >> (8u * i)));
}

static u64 now_us(void) {
    u64 ts[2] = {0, 0};
    sc6(SYS_clock_get, 1, (i64)ts, 0, 0, 0, 0);
    return ts[0] * 1000000ull + ts[1] / 1000ull;
}

static u64 fnv1a_64(const u8 *b, u32 n) {
    u64 h = 14695981039346656037ull;
    for (u32 i = 0; i < n; ++i) {
        h ^= (u64)b[i];
        h *= 1099511628211ull;
    }
    return h;
}

static u32 cp_setup(void) {
    g_alloc = (dmm_alloc_fn)dlsym(RTLD_DEFAULT, "_Z9dmm_allocjPj");
    g_free  = (dmm_free_fn)dlsym(RTLD_DEFAULT, "_Z8dmm_freej");
    g_dma   = (sen_dma_fn)dlsym(RTLD_DEFAULT, "sen_dma_transfer");
    if (!g_alloc || !g_free || !g_dma) return ST_NO_SYMBOLS;

    g_phys = g_alloc(4096u, &g_handle);
    if (!g_phys || (g_phys & 63ull) || g_phys < 0x400000000ull || g_phys + 4096ull > 0x500000000ull)
        return ST_DMM_ALLOC;

    i64 fd = sc6(SYS_openat, AT_FDCWD, (i64)"/dev/mem", A64_O_RDWR_SYNC, 0, 0, 0);
    if (fd < 0) return ST_DEVMEM;
    u64 lead = g_phys & 4095ull;
    g_map_len = (lead + 4096ull + 4095ull) & ~4095ull;
    i64 m = sc6(SYS_mmap, 0, (i64)g_map_len, 3, 1, fd, (i64)(g_phys - lead));
    sc6(SYS_close, fd, 0, 0, 0, 0, 0);
    if (m < 0 || ((u64)m & 4095ull)) return ST_MMAP;
    g_map_base = (u64)m;
    g_mapped = g_map_base + lead;
    return ST_OK;
}

static void cp_teardown(void) {
    if (g_map_base) sc6(SYS_munmap, (i64)g_map_base, (i64)g_map_len, 0, 0, 0, 0);
    if (g_free && g_handle) g_free(g_handle);
}

/* CP -> AP copy of whole 64-byte lines, staged through one DMM page. */
static u32 read_cp_ro(u32 cp_va, u8 *dst, u32 count) {
    u32 aligned_va = cp_va & ~63u;
    u32 lead = cp_va - aligned_va;
    u32 aligned_len = (lead + count + 63u) & ~63u;
    if (aligned_len > 4096u) return 0;
    volatile u8 *p = (volatile u8 *)g_mapped;
    for (u32 i = 0; i < aligned_len; ++i) p[i] = 0xeeu;
    if (g_dma(0u, (u64)aligned_va, g_phys, aligned_len) != 0u) return 0;
    for (u32 i = 0; i < count; ++i) dst[i] = p[lead + i];
    return 1;
}

static u32 identity_ok(void) {
    for (u32 i = 0; i < sizeof(k_identity) / sizeof(k_identity[0]); ++i) {
        if (!read_cp_ro(k_identity[i].va, g_page, 4096u)) return 0;
        if (fnv1a_64(g_page, 4096u) != k_identity[i].fnv) return 0;
    }
    return 1;
}

static void put_sample(void) {
    u64 t = now_us();
    put_u32((u32)t);
    put_u32((u32)(t >> 32));
    u32 mask_at = g_len, mask = 0;
    put_u32(0);
    put_u32(0);
    for (u32 r = 0; r < REGIONS; ++r) {
        u32 ok = read_cp_ro(k_regions[r].va, g_page, k_regions[r].len);
        mask |= ok << r;
        for (u32 i = 0; i < k_regions[r].len; ++i) put_u8(ok ? g_page[i] : 0u);
    }
    g_out[mask_at] = (u8)mask;
    g_out[mask_at + 1u] = (u8)(mask >> 8);
}

static void write_receipt(void) {
    i64 fd = sc6(SYS_openat, AT_FDCWD, (i64)RECEIPT_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644, 0, 0);
    if (fd < 0) return;
    for (u32 off = 0; off < g_len;) {
        i64 w = sc6(SYS_write, fd, (i64)(g_out + off), (i64)(g_len - off), 0, 0, 0);
        if (w <= 0) break;
        off += (u32)w;
    }
    sc6(SYS_close, fd, 0, 0, 0, 0, 0);
}

__attribute__((constructor))
static void a1_lens_probe_ro(void) {
    u32 st = cp_setup();
    if (st == ST_OK && !identity_ok()) st = ST_IDENTITY;
    u32 samples = st == ST_OK ? SAMPLES : 0u;

    static const char magic[8] = {'A', '1', 'L', 'E', 'N', 'S', 'P', '1'};
    for (u32 i = 0; i < 8u; ++i) put_u8((u8)magic[i]);
    put_u32(PROBE_VERSION);
    put_u32(st);
    put_u32((u32)REGIONS);
    put_u32(samples);
    for (u32 r = 0; r < REGIONS; ++r) {
        put_u32(k_regions[r].va);
        put_u32(k_regions[r].len);
    }
    for (u32 s = 0; s < samples; ++s) {
        if (s) {
            u64 ts[2] = {0, SAMPLE_GAP_US * 1000ull};
            sc6(SYS_nanosleep, (i64)ts, 0, 0, 0, 0, 0);
        }
        put_sample();
    }
    cp_teardown();
    write_receipt();
}
