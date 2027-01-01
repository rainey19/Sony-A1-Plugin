/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Diagnostic builds only (build.py --lens-live-log). Included by lens_tc.h. Read-only.
 *
 * After each use of the shutter button, saves the CP's decoded lens and exposure values, so the live focal
 * length and aperture fields can be identified by comparing lenses, settings and photo EXIF.
 * - Text, one entry per use: A1LENSLV.TXT on every mounted card, and camera memory.
 * - Snapshots of the regions below: camera memory only. After the first, only changed 64-byte lines are kept.
 * `a1_manager.py fetch-log` reads both copies in camera memory; tools/decode_lens_live.py decodes the snapshots.
 *
 * Snapshot files a1-lens-snap0.bin to 9, read as one: "A1LSNAP1", then per snapshot: "SNAP", u32 entry, u32 read errors, u32 line count,
 * u64 clock ns, then per line: u32 address and 64 bytes. All little-endian.
 */
#define TL_SNAP_PATH  "/tmp_wbshd/a1-lens-snap0.bin"
#define TL_SNAP_DIGIT (sizeof TL_SNAP_PATH - 6u)
#define TL_SNAP_PART  393216u /* split, because larger USB transfers are untested */
#define TL_SNAP_PARTS 10u     /* these files live in RAM */
static const struct { u32 va, len; } k_tl_regions[] = {
    { 0x00FC8000u, 0x03000u },
    { 0x0123B000u, 0x01000u }, /* live aperture range */
    { 0x01470000u, 0x18000u }, /* exposure and lens state */
    { 0x01520000u, 0x10000u }, /* last focal length */
    { 0x0156C000u, 0x05000u },
    { 0x01AD5000u, 0x01000u }, /* lens record */
    { 0x020E2000u, 0x02000u }, /* decoded message history */
};
#define TL_SNAP_BYTES 0x34000u
#define TL_LINE 64u

extern u32 ext_live_write(const char *, const void *, u32, u32 *);

static char g_tl_text[262144];
static u8 g_tl_prev[TL_SNAP_BYTES], g_tl_out[32u + TL_SNAP_BYTES / TL_LINE * (TL_LINE + 4u)];
static struct { u32 len, entries, due, armed, tries, why, started, snaps, part, bytes; } tl;

static void tl_str(const char *s) {
    while (*s && tl.len < sizeof g_tl_text) g_tl_text[tl.len++] = *s++;
}
static void tl_num(const char *key, u64 v, u32 base) {
    char t[21];
    u32 n = sizeof t - 1u;
    t[n] = 0;
    do { t[--n] = "0123456789abcdef"[v % base]; v /= base; } while (v);
    tl_str(key);
    tl_str(t + n);
}
static void tl_hex(const char *key, const u8 *p, u32 n) {
    tl_str(key);
    for (u32 i = 0; i < n; i++) {
        char t[3] = { "0123456789abcdef"[p[i] >> 4], "0123456789abcdef"[p[i] & 15u], 0 };
        tl_str(t);
    }
    tl_str("\r\n");
}
static void tl_le32(u8 *p, u32 v) { for (u32 i = 0; i < 4u; i++) p[i] = (u8)(v >> (8u * i)); }

static int tl_append(const u8 *p, u32 len) {
    char path[] = TL_SNAP_PATH;
    path[TL_SNAP_DIGIT] = (char)('0' + tl.part);
    i64 fd = sc6(SYS_openat, AT_FDCWD, (i64)path,
                 O_WRONLY | O_CREAT | (tl.bytes ? 02000 /* O_APPEND */ : O_TRUNC), 0644, 0, 0);
    if (fd < 0) return 0;
    u32 off = 0;
    while (off < len) {
        i64 w = sc6(SYS_write, fd, (i64)(p + off), (i64)(len - off), 0, 0, 0);
        if (w <= 0) break;
        off += (u32)w;
    }
    sc6(SYS_close, fd, 0, 0, 0, 0, 0);
    return off == len;
}
static void tl_snapshot(u64 now) {
    u32 at = 0, out = 32u, lines = 0, errors = 0;
    for (u32 r = 0; r < sizeof k_tl_regions / sizeof *k_tl_regions; r++) {
        for (u32 off = 0; off < k_tl_regions[r].len; off += 4096u, at += 4096u) {
            if (!read_cp_ro(k_tl_regions[r].va + off, g_page, 4096u)) { errors++; continue; }
            for (u32 i = 0; i < 4096u; i += TL_LINE) {
                u32 same = tl.snaps != 0;
                for (u32 j = 0; same && j < TL_LINE; j++) same = g_page[i + j] == g_tl_prev[at + i + j];
                if (same) continue;
                memcpy(g_tl_prev + at + i, g_page + i, TL_LINE);
                tl_le32(g_tl_out + out, k_tl_regions[r].va + off + i);
                memcpy(g_tl_out + out + 4u, g_page + i, TL_LINE);
                out += TL_LINE + 4u;
                lines++;
            }
        }
    }
    memcpy(g_tl_out, "SNAP", 4u);
    tl_le32(g_tl_out + 4u, tl.entries);
    tl_le32(g_tl_out + 8u, errors);
    tl_le32(g_tl_out + 12u, lines);
    tl_le32(g_tl_out + 16u, (u32)now);
    tl_le32(g_tl_out + 20u, (u32)(now >> 32));
    memset(g_tl_out + 24u, 0, 8u);
    if (tl.bytes + out > TL_SNAP_PART && tl.part < TL_SNAP_PARTS) { tl.part++; tl.bytes = 0; }
    u32 full = tl.part >= TL_SNAP_PARTS, ok = !full && tl_append(g_tl_out, out);
    /* Later snapshots only hold changes, so nothing may follow a missing one. */
    if (ok) { tl.snaps++; tl.bytes += out; } else tl.part = TL_SNAP_PARTS;
    tl_num("snapshot lines=", lines, 10u);
    tl_num(" errors=", errors, 10u);
    tl_str(ok ? " saved\r\n" : full ? " not saved: full\r\n" : " not saved: write failed\r\n");
}


/* Called only while the camera is idle and the lens step is done. */
static void tl_capture(void) {
    u8 b[100], name[32];
    u64 now = clock_ns(CLOCK_REALTIME);
    tl.armed = 0;
    if (tl.len + 1024u > sizeof g_tl_text) return; /* full */
    tl_num("\r\nentry=", ++tl.entries, 10u);
    tl_num(" ms=", clock_ns(CLOCK_MONOTONIC) / 1000000ull, 10u);
    tl_num(" clock=", now / 1000000000ull, 10u);
    tl_str("\r\n");
    if (read_cp_ro(TC_STARTUP_VA, b, 12u)) tl_hex("state=", b, 12u);
    if (read_cp_ro(TC_REC_VA, b, sizeof b)) tl_hex("record=", b, sizeof b);
    if (read_cp_ro(TC_REC_VA + 379u, name, sizeof name)) tl_hex("name=", name, sizeof name);
    tl_snapshot(now);
    tl.due = 1;
    tl.tries = 0;
}

/* The memory copy comes first and also records why an earlier card write failed. */
static void tl_memory(void) {
    write_file_all("/tmp_wbshd/a1-lens-live.txt", (const u8 *)g_tl_text, tl.len);
}
/* Called from every tc_poll() while the camera is idle, whatever state the lens step is in. */
static void tl_save(void) {
    u32 drives = 0, why;
    if (!tl.started) {
        tl.started = 1;
        if (tl_append((const u8 *)"A1LSNAP1", 8u)) tl.bytes = 8u; else tl.part = TL_SNAP_PARTS;
        tl_str("A1 LENS LIVE v11\r\nready\r\n");
        tl.due = 1;
    }
    if (!tl.due) return;
    if (!tl.tries) tl_memory();
    why = ext_live_write("A1LENSLV.TXT", g_tl_text, tl.len, &drives);
    if (!why || ++tl.tries >= 20u) tl.due = 0;
    if (why && why != tl.why) {
        tl_num("card write failed why=", why, 16u);
        tl_num(" drives=", drives, 16u);
        tl_str("\r\n");
        tl_memory();
    }
    tl.why = why;
}
