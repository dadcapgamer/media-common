/* Tag readers: ID3v2.2 / 2.3 / 2.4 (+ ID3v1), FLAC metadata blocks, Ogg Vorbis comments and MP4
 * (iTunes "ilst") atoms. All text comes out as UTF-8. Embedded art is located (file offset +
 * length), not read, so scanning a big library stays light. */
#include "mc.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ text helpers */
static void put_utf8(char *o, size_t n, size_t *k, uint32_t c) {
    char b[4];
    int l;
    if (c < 0x80) { b[0] = (char)c; l = 1; }
    else if (c < 0x800) { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); l = 2; }
    else if (c < 0x10000) { b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | ((c >> 6) & 63)); b[2] = (char)(0x80 | (c & 63)); l = 3; }
    else { b[0] = (char)(0xF0 | c >> 18); b[1] = (char)(0x80 | ((c >> 12) & 63)); b[2] = (char)(0x80 | ((c >> 6) & 63)); b[3] = (char)(0x80 | (c & 63)); l = 4; }
    if (*k + (size_t)l >= n) return;
    memcpy(o + *k, b, (size_t)l);
    *k += (size_t)l;
}

/* enc: 0 Latin-1, 1 UTF-16 with BOM, 2 UTF-16BE, 3 UTF-8. Stops at the first NUL. */
static void to_utf8(const uint8_t *s, size_t len, int enc, char *o, size_t n) {
    size_t k = 0;
    if (!n) return;
    if (enc == 1 || enc == 2) {
        bool le = false;
        if (enc == 1 && len >= 2) {
            if (s[0] == 0xFF && s[1] == 0xFE) { le = true; s += 2; len -= 2; }
            else if (s[0] == 0xFE && s[1] == 0xFF) { s += 2; len -= 2; }
        }
        for (size_t i = 0; i + 1 < len; i += 2) {
            uint32_t c = le ? (uint32_t)(s[i] | s[i + 1] << 8) : (uint32_t)(s[i] << 8 | s[i + 1]);
            if (!c) break;
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < len) {
                uint32_t d = le ? (uint32_t)(s[i + 2] | s[i + 3] << 8) : (uint32_t)(s[i + 2] << 8 | s[i + 3]);
                if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i += 2; }
            }
            put_utf8(o, n, &k, c);
        }
    } else if (enc == 3) {
        for (size_t i = 0; i < len && s[i]; i++) if (k + 1 < n) o[k++] = (char)s[i];
    } else {
        for (size_t i = 0; i < len && s[i]; i++) put_utf8(o, n, &k, s[i]);
    }
    o[k] = 0;
    while (k > 0 && (o[k - 1] == ' ' || o[k - 1] == '\r' || o[k - 1] == '\n')) o[--k] = 0;   /* trailing space */
}

static void set_if_empty(char *dst, size_t n, const char *src) { if (!dst[0] && src[0]) snprintf(dst, n, "%s", src); }
static int lead_int(const char *s) { while (*s == ' ' || *s == '(') s++; return atoi(s); }
static int year_of(const char *s) { int y = 0; for (int i = 0; i < 4 && isdigit((unsigned char)s[i]); i++) y = y * 10 + (s[i] - '0'); return y >= 1000 ? y : 0; }

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t be24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static uint32_t syncsafe(const uint8_t *p) { return (uint32_t)(p[0] & 127) << 21 | (uint32_t)(p[1] & 127) << 14 | (uint32_t)(p[2] & 127) << 7 | (p[3] & 127); }

/* A "key=value" Vorbis / FLAC comment. */
static void vorbis_field(McTags *t, const char *c, size_t len) {
    char b[256];
    size_t l = len < sizeof b - 1 ? len : sizeof b - 1;
    memcpy(b, c, l);
    b[l] = 0;
    char *eq = strchr(b, '=');
    if (!eq) return;
    *eq = 0;
    const char *v = eq + 1;
    if (!mc_strcasecmp(b, "TITLE")) set_if_empty(t->title, sizeof t->title, v);
    else if (!mc_strcasecmp(b, "ARTIST")) set_if_empty(t->artist, sizeof t->artist, v);
    else if (!mc_strcasecmp(b, "ALBUM")) set_if_empty(t->album, sizeof t->album, v);
    else if (!mc_strcasecmp(b, "ALBUMARTIST") || !mc_strcasecmp(b, "ALBUM ARTIST")) set_if_empty(t->albumartist, sizeof t->albumartist, v);
    else if (!mc_strcasecmp(b, "GENRE")) set_if_empty(t->genre, sizeof t->genre, v);
    else if (!mc_strcasecmp(b, "TRACKNUMBER")) { if (!t->track) t->track = lead_int(v); }
    else if (!mc_strcasecmp(b, "DISCNUMBER")) { if (!t->disc) t->disc = lead_int(v); }
    else if (!mc_strcasecmp(b, "DATE") || !mc_strcasecmp(b, "YEAR")) { if (!t->year) t->year = year_of(v); }
}

static void vorbis_block(McTags *t, const uint8_t *p, size_t len) {
    if (len < 8) return;
    uint32_t vl = le32(p);
    if (vl > len - 8) return;
    size_t o = 4 + vl;
    uint32_t n = le32(p + o);
    o += 4;
    for (uint32_t i = 0; i < n && o + 4 <= len; i++) {
        uint32_t cl = le32(p + o);
        o += 4;
        if (cl > len - o) break;
        vorbis_field(t, (const char *)p + o, cl);
        o += cl;
    }
}

/* ------------------------------------------------------------------ ID3v2 */
static size_t unsync(uint8_t *b, size_t n) {   /* FF 00 -> FF */
    size_t w = 0;
    for (size_t r = 0; r < n; r++) {
        b[w++] = b[r];
        if (b[r] == 0xFF && r + 1 < n && b[r + 1] == 0x00) r++;
    }
    return w;
}

/* Skips the APIC / PIC header; returns the image's offset within the frame body, or -1. */
static int pic_header(const uint8_t *b, size_t n, bool v22, int *type) {
    if (n < 4) return -1;
    int enc = b[0];
    size_t o = 1;
    if (v22) o += 3;
    else { while (o < n && b[o]) o++; o++; }   /* MIME type */
    if (o >= n) return -1;
    *type = b[o++];
    if (enc == 1 || enc == 2) { while (o + 1 < n && (b[o] || b[o + 1])) o += 2; o += 2; }
    else { while (o < n && b[o]) o++; o++; }
    return o < n ? (int)o : -1;
}

static void id3_text(McTags *t, const char *id, const uint8_t *b, size_t n) {
    if (n < 2) return;
    char v[256];
    to_utf8(b + 1, n - 1, b[0], v, sizeof v);
    if (!v[0]) return;
    if (!strcmp(id, "TIT2") || !strcmp(id, "TT2")) set_if_empty(t->title, sizeof t->title, v);
    else if (!strcmp(id, "TPE1") || !strcmp(id, "TP1")) set_if_empty(t->artist, sizeof t->artist, v);
    else if (!strcmp(id, "TALB") || !strcmp(id, "TAL")) set_if_empty(t->album, sizeof t->album, v);
    else if (!strcmp(id, "TPE2") || !strcmp(id, "TP2")) set_if_empty(t->albumartist, sizeof t->albumartist, v);
    else if (!strcmp(id, "TCON") || !strcmp(id, "TCO")) {
        const char *g = v;
        if (g[0] == '(') { const char *e = strchr(g, ')'); g = e ? e + 1 : ""; }   /* "(13)Pop" */
        bool numeric = true;
        for (const char *p = g; *p; p++) if (!isdigit((unsigned char)*p)) numeric = false;
        if (!numeric) set_if_empty(t->genre, sizeof t->genre, g);
    }
    else if (!strcmp(id, "TRCK") || !strcmp(id, "TRK")) { if (!t->track) t->track = lead_int(v); }
    else if (!strcmp(id, "TPOS") || !strcmp(id, "TPA")) { if (!t->disc) t->disc = lead_int(v); }
    else if (!strcmp(id, "TYER") || !strcmp(id, "TDRC") || !strcmp(id, "TYE") || !strcmp(id, "TDOR")) { if (!t->year) t->year = year_of(v); }
    else if (!strcmp(id, "TLEN") || !strcmp(id, "TLE")) { if (!t->duration_ms) t->duration_ms = atoi(v); }
}

/* Parses a whole tag held in memory (base = file offset of b[0], or -1 when the bytes were
 * un-synchronised and offsets no longer match the file). */
static void id3_frames(McTags *t, uint8_t *b, size_t n, int ver, long long base, int *best_type) {
    bool v22 = ver == 2;
    size_t hl = v22 ? 6 : 10, o = 0;
    while (o + hl <= n) {
        if (!b[o]) break;   /* padding */
        char id[5] = { 0 };
        memcpy(id, b + o, v22 ? 3 : 4);
        for (int i = 0; id[i]; i++) if (!isalnum((unsigned char)id[i])) return;
        size_t fl;
        unsigned flags = 0;
        if (v22) fl = be24(b + o + 3);
        else {
            fl = ver == 4 ? syncsafe(b + o + 4) : be32(b + o + 4);
            /* some 2.4 writers use plain sizes: prefer whichever lands on a frame or padding */
            if (ver == 4 && o + hl + fl + 4 <= n && !isalnum(b[o + hl + fl]) && b[o + hl + fl]) {
                size_t alt = be32(b + o + 4);
                if (o + hl + alt <= n && (o + hl + alt == n || !b[o + hl + alt] || isalnum(b[o + hl + alt]))) fl = alt;
            }
            flags = (unsigned)(b[o + 8] << 8 | b[o + 9]);
        }
        size_t body = o + hl;
        if (fl > n - body) break;
        uint8_t *fb = b + body;
        size_t fn = fl;
        long long foff = base >= 0 ? base + (long long)body : -1;
        bool skip = false;
        if (ver == 4) {
            if (flags & 0x000C) skip = true;                     /* compressed / encrypted */
            if (flags & 0x0001) { fb += 4; fn = fn >= 4 ? fn - 4 : 0; if (foff >= 0) foff += 4; }   /* data length */
            if (flags & 0x0002) { fn = unsync(fb, fn); foff = -1; }
        } else if (ver == 3 && (flags & 0x00C0)) skip = true;
        if (!skip) {
            if (id[0] == 'T') id3_text(t, id, fb, fn);
            else if (!strcmp(id, "APIC") || !strcmp(id, "PIC")) {
                int type = 0, ho = pic_header(fb, fn, v22, &type);
                bool better = *best_type < 0 || (type == 3 && *best_type != 3);
                if (ho >= 0 && better) {
                    *best_type = type;
                    t->art_off = foff >= 0 ? foff + ho : -1;   /* -1: re-read the tag to get it */
                    t->art_len = (int)(fn - (size_t)ho);
                }
            }
        }
        o = body + fl;
    }
}

/* Returns the tag's total size (0 if none). If art_out, extracts the chosen picture instead. */
static long long id3v2(FILE *f, McTags *t, uint8_t **art_out, int *art_len) {
    uint8_t h[10];
    fseek(f, 0, SEEK_SET);
    if (fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4) return 0;
    int ver = h[3];
    size_t size = syncsafe(h + 6);
    long long total = 10 + (long long)size + ((h[5] & 0x10) ? 10 : 0);
    if (size > 32u * 1024 * 1024) return total;
    /* Without art we only need the text frames: read up to 256 KB and locate the picture. */
    bool whole_unsync = ver < 4 && (h[5] & 0x80);
    size_t want = art_out || whole_unsync ? size : AS_MIN(size, (size_t)256 * 1024);
    uint8_t *b = malloc(want ? want : 1);
    if (!b) return total;
    size_t n = fread(b, 1, want, f);
    long long base = 10;
    size_t o = 0;
    if (h[5] & 0x40) {   /* extended header */
        size_t el = ver == 4 ? syncsafe(b) : be32(b) + 4;
        if (el < n) o = el;
    }
    if (whole_unsync) { n = o + unsync(b + o, n - o); base = -1; }
    McTags tmp;
    McTags *dst = t ? t : &tmp;
    if (!t) memset(&tmp, 0, sizeof tmp);
    int best = -1;
    /* Frames that run past what we read (a big picture early in the tag) still get located,
     * because id3_frames only needs their headers; finish locating them with seeks. */
    id3_frames(dst, b + o, n - o, ver, base >= 0 ? base + (long long)o : -1, &best);
    if (want < size && base >= 0 && best < 0) {
        /* picture frame beyond the 256 KB window: walk frame headers on disk */
        long long off = 10 + (long long)o;
        bool v22 = ver == 2;
        int hl = v22 ? 6 : 10;
        while (off + hl < 10 + (long long)size) {
            uint8_t fh[10];
            fseek(f, (long)off, SEEK_SET);
            if (fread(fh, 1, (size_t)hl, f) != (size_t)hl || !fh[0]) break;
            size_t fl = v22 ? be24(fh + 3) : ver == 4 ? syncsafe(fh + 4) : be32(fh + 4);
            if ((!v22 && !memcmp(fh, "APIC", 4)) || (v22 && !memcmp(fh, "PIC", 3))) {
                uint8_t pb[600];
                size_t pn = fread(pb, 1, AS_MIN(fl, sizeof pb), f);
                int type = 0, ho = pic_header(pb, pn, v22, &type);
                if (ho >= 0) { dst->art_off = off + hl + ho; dst->art_len = (int)(fl - (size_t)ho); break; }
            }
            off += hl + (long long)fl;
        }
    }
    if (art_out && dst->art_len > 0) {
        /* extraction path (un-synchronised tags): find the picture in the decoded bytes again */
        best = -1;
        McTags again;
        memset(&again, 0, sizeof again);
        id3_frames(&again, b + o, n - o, ver, 0, &best);   /* base 0: offsets relative to b + o */
        if (again.art_len > 0 && again.art_off >= 0 && (size_t)(again.art_off + again.art_len) <= n - o) {
            *art_out = malloc((size_t)again.art_len);
            if (*art_out) { memcpy(*art_out, b + o + again.art_off, (size_t)again.art_len); *art_len = again.art_len; }
        }
    }
    free(b);
    return total;
}

static void id3v1(FILE *f, McTags *t) {
    uint8_t b[128];
    if (fseek(f, -128, SEEK_END) != 0 || fread(b, 1, 128, f) != 128 || memcmp(b, "TAG", 3)) return;
    char v[96];
    to_utf8(b + 3, 30, 0, v, sizeof v); set_if_empty(t->title, sizeof t->title, v);
    to_utf8(b + 33, 30, 0, v, sizeof v); set_if_empty(t->artist, sizeof t->artist, v);
    to_utf8(b + 63, 30, 0, v, sizeof v); set_if_empty(t->album, sizeof t->album, v);
    char y[5] = { 0 };
    memcpy(y, b + 93, 4);
    if (!t->year) t->year = year_of(y);
    if (!t->track && b[125] == 0 && b[126]) t->track = b[126];
}

/* ------------------------------------------------------------------ FLAC */
static bool flac(FILE *f, long long start, McTags *t) {
    uint8_t h[4];
    fseek(f, (long)start, SEEK_SET);
    if (fread(h, 1, 4, f) != 4 || memcmp(h, "fLaC", 4)) return false;
    long long off = start + 4;
    for (int guard = 0; guard < 128; guard++) {
        if (fread(h, 1, 4, f) != 4) break;
        bool last = h[0] & 0x80;
        int type = h[0] & 0x7F;
        uint32_t len = be24(h + 1);
        off += 4;
        if (type == 0 && len >= 18) {   /* STREAMINFO: sample rate + total samples */
            uint8_t s[18];
            if (fread(s, 1, 18, f) == 18) {
                uint32_t rate = (uint32_t)s[10] << 12 | (uint32_t)s[11] << 4 | s[12] >> 4;
                uint64_t total = (uint64_t)(s[13] & 15) << 32 | be32(s + 14);
                if (rate) t->duration_ms = (int)(total * 1000 / rate);
            }
        } else if (type == 4 && len < 1024 * 1024) {
            uint8_t *b = malloc(len);
            if (b && fread(b, 1, len, f) == len) vorbis_block(t, b, len);
            free(b);
        } else if (type == 6 && len > 32) {
            uint8_t p[8];
            if (fread(p, 1, 8, f) == 8) {
                uint32_t ptype = be32(p), ml = be32(p + 4);
                long long q = off + 8 + ml;
                fseek(f, (long)q, SEEK_SET);
                uint8_t d[4];
                if (fread(d, 1, 4, f) == 4) {
                    uint32_t dl = be32(d);
                    q += 4 + dl + 16;
                    fseek(f, (long)q, SEEK_SET);
                    if (fread(d, 1, 4, f) == 4) {
                        uint32_t il = be32(d);
                        if (!t->art_len || ptype == 3) { t->art_off = q + 4; t->art_len = (int)il; }
                    }
                }
            }
        }
        off += len;
        if (last) break;
        fseek(f, (long)off, SEEK_SET);
    }
    return true;
}

/* ------------------------------------------------------------------ Ogg Vorbis */
static bool ogg(FILE *f, McTags *t) {
    enum { CAP = 96 * 1024 };
    uint8_t *pkt = malloc(CAP);
    if (!pkt) return false;
    size_t plen = 0;
    int npkt = 0;
    bool ok = false;
    uint32_t rate = 0;
    fseek(f, 0, SEEK_SET);
    for (int page = 0; page < 64 && npkt < 2; page++) {
        uint8_t h[27], seg[255];
        if (fread(h, 1, 27, f) != 27 || memcmp(h, "OggS", 4)) break;
        int ns = h[26];
        if (fread(seg, 1, (size_t)ns, f) != (size_t)ns) break;
        for (int i = 0; i < ns && npkt < 2; i++) {
            size_t l = seg[i];
            if (plen + l <= CAP) { if (fread(pkt + plen, 1, l, f) != l) goto done; plen += l; }
            else fseek(f, (long)l, SEEK_CUR);
            if (seg[i] < 255) {   /* packet ends */
                if (npkt == 0) {
                    if (plen >= 16 && !memcmp(pkt, "\x01vorbis", 7)) rate = le32(pkt + 12);
                    else goto done;
                } else if (plen > 7 && !memcmp(pkt, "\x03vorbis", 7)) {
                    vorbis_block(t, pkt + 7, plen - 7);
                    ok = true;
                }
                npkt++;
                plen = 0;
            }
        }
    }
done:
    free(pkt);
    /* duration: the granule position of the last page */
    if (rate) {
        uint8_t b[8192];
        fseek(f, 0, SEEK_END);
        long size = ftell(f), from = size > (long)sizeof b ? size - (long)sizeof b : 0;
        fseek(f, from, SEEK_SET);
        size_t n = fread(b, 1, sizeof b, f);
        for (long i = (long)n - 27; i >= 0; i--)
            if (!memcmp(b + i, "OggS", 4)) {
                uint64_t g = 0;
                for (int k = 7; k >= 0; k--) g = g << 8 | b[i + 6 + k];
                if (g != (uint64_t)-1) t->duration_ms = (int)(g * 1000 / rate);
                break;
            }
    }
    return ok || rate;
}

/* ------------------------------------------------------------------ MP4 */
/* Films run past 2 GB, and the C library's fseek / ftell are 32-bit here, so a moov at the end of
 * a big file (common) was out of reach: MP4 atoms are read with the system's 64-bit file calls. */
#if defined(__vita__)
#include <psp2/io/fcntl.h>
static int raw_open(const char *p) { int fd = sceIoOpen(p, SCE_O_RDONLY, 0); return fd < 0 ? -1 : fd; }
static void raw_close(int fd) { sceIoClose(fd); }
static long long raw_size(int fd) { return (long long)sceIoLseek(fd, 0, SCE_SEEK_END); }
static bool raw_seek(int fd, long long off) { return (long long)sceIoLseek(fd, (SceOff)off, SCE_SEEK_SET) == off; }
static int raw_rd(int fd, void *b, size_t n) { return sceIoRead(fd, b, (SceSize)n); }
#elif defined(__psp__)
#include <pspiofilemgr.h>
static int raw_open(const char *p) { int fd = sceIoOpen(p, PSP_O_RDONLY, 0); return fd < 0 ? -1 : fd; }
static void raw_close(int fd) { sceIoClose(fd); }
static long long raw_size(int fd) { return (long long)sceIoLseek(fd, 0, PSP_SEEK_END); }
static bool raw_seek(int fd, long long off) { return (long long)sceIoLseek(fd, (SceOff)off, PSP_SEEK_SET) == off; }
static int raw_rd(int fd, void *b, size_t n) { return sceIoRead(fd, b, (SceSize)n); }
#else
#include <fcntl.h>
#include <unistd.h>
static int raw_open(const char *p) { return open(p, O_RDONLY); }
static void raw_close(int fd) { close(fd); }
static long long raw_size(int fd) { return (long long)lseek(fd, 0, SEEK_END); }
static bool raw_seek(int fd, long long off) { return (long long)lseek(fd, (off_t)off, SEEK_SET) == off; }
static int raw_rd(int fd, void *b, size_t n) { return (int)read(fd, b, n); }
#endif
/* n bytes at off; how many arrived */
static size_t raw_read(int fd, long long off, void *b, size_t n) {
    if (!raw_seek(fd, off)) return 0;
    size_t got = 0;
    while (got < n) { int r = raw_rd(fd, (uint8_t *)b + got, n - got); if (r <= 0) break; got += (size_t)r; }
    return got;
}

static void mp4_item(int fd, McTags *t, const uint8_t *name, long long off, long long end) {
    while (off + 16 <= end) {   /* children: "data" atoms */
        uint8_t h[16];
        if (raw_read(fd, off, h, 16) != 16) return;
        uint32_t sz = be32(h);
        if (sz < 16 || off + sz > end) return;
        if (!memcmp(h + 4, "data", 4)) {
            uint32_t type = be32(h + 8) & 0xFFFFFF;
            long long doff = off + 16;
            uint32_t dl = sz - 16;
            if (!memcmp(name, "covr", 4)) {
                if (!t->art_len) { t->art_off = doff; t->art_len = (int)dl; }
            } else if (!memcmp(name, "trkn", 4) || !memcmp(name, "disk", 4)) {
                uint8_t d[6];
                if (dl >= 6 && raw_read(fd, doff, d, 6) == 6) {
                    int v = d[2] << 8 | d[3];
                    if (name[0] == 't') { if (!t->track) t->track = v; }
                    else if (!t->disc) t->disc = v;
                }
            } else if (type == 1 && dl < 1024) {
                uint8_t d[1024];
                char v[256];
                if (raw_read(fd, doff, d, dl) == dl) {
                    to_utf8(d, dl, 3, v, sizeof v);
                    if (!memcmp(name, "\xA9nam", 4)) set_if_empty(t->title, sizeof t->title, v);
                    else if (!memcmp(name, "\xA9" "ART", 4)) set_if_empty(t->artist, sizeof t->artist, v);
                    else if (!memcmp(name, "\xA9" "alb", 4)) set_if_empty(t->album, sizeof t->album, v);
                    else if (!memcmp(name, "aART", 4)) set_if_empty(t->albumartist, sizeof t->albumartist, v);
                    else if (!memcmp(name, "\xA9gen", 4)) set_if_empty(t->genre, sizeof t->genre, v);
                    else if (!memcmp(name, "\xA9" "day", 4)) { if (!t->year) t->year = year_of(v); }
                }
            }
            return;
        }
        off += sz;
    }
}

static bool mp4_walk(int fd, McTags *t, long long off, long long end, int depth, bool *any) {
    for (int guard = 0; off + 8 <= end && guard < 4096; guard++) {
        uint8_t h[16];
        if (raw_read(fd, off, h, 8) != 8) return false;
        long long sz = be32(h);
        int hl = 8;
        if (sz == 1) {
            if (raw_read(fd, off + 8, h + 8, 8) != 8) return false;
            sz = (long long)be32(h + 8) << 32 | be32(h + 12);
            hl = 16;
        } else if (sz == 0) sz = end - off;
        if (sz < hl || off + sz > end) return depth > 0;
        const uint8_t *ty = h + 4;
        if (depth == 0 && !memcmp(ty, "ftyp", 4)) *any = true;
        if (!memcmp(ty, "moov", 4) || !memcmp(ty, "udta", 4) || !memcmp(ty, "ilst", 4))
            mp4_walk(fd, t, off + hl, off + sz, depth + 1, any);
        else if (!memcmp(ty, "meta", 4))
            mp4_walk(fd, t, off + hl + 4, off + sz, depth + 1, any);   /* full box: skip version/flags */
        else if (!memcmp(ty, "mvhd", 4)) {
            uint8_t m[32];
            if (raw_read(fd, off + hl, m, 32) >= 20) {
                uint32_t scale;
                uint64_t dur;
                if (m[0] == 1) { scale = be32(m + 20); dur = (uint64_t)be32(m + 24) << 32 | be32(m + 28); }
                else { scale = be32(m + 12); dur = be32(m + 16); }
                if (scale) t->duration_ms = (int)(dur * 1000 / scale);
            }
        } else if (depth >= 3) {   /* an ilst item */
            uint8_t name[4];
            memcpy(name, ty, 4);
            mp4_item(fd, t, name, off + hl, off + sz);
            *any = true;
        }
        off += sz;
    }
    return true;
}

/* ------------------------------------------------------------------ entry points */
bool mc_tags_read(const char *path, McTags *t) {
    memset(t, 0, sizeof *t);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    uint8_t m[12] = { 0 };
    size_t got = fread(m, 1, 12, f);
    bool found = false;
    if (got >= 8 && !memcmp(m + 4, "ftyp", 4)) {
        int fd = raw_open(path);
        if (fd >= 0) {
            bool any = false;
            mp4_walk(fd, t, 0, raw_size(fd), 0, &any);
            found = any;
            raw_close(fd);
        }
    } else if (got >= 4 && !memcmp(m, "OggS", 4)) {
        found = ogg(f, t);
    } else {
        long long skip = id3v2(f, t, NULL, NULL);
        found = skip > 0;
        if (flac(f, skip, t)) found = true;
        if (!t->title[0] || !t->artist[0]) { id3v1(f, t); found = found || t->title[0]; }
    }
    fclose(f);
    return found;
}

uint8_t *mc_tags_art(const char *path, long long off, int len) {
    if (len <= 0 || len > 16 * 1024 * 1024) return NULL;
    if (off > 0) {   /* anywhere in the file, past 2 GB too */
        int fd = raw_open(path);
        if (fd < 0) return NULL;
        uint8_t *b = malloc((size_t)len);
        if (b && raw_read(fd, off, b, (size_t)len) != (size_t)len) { free(b); b = NULL; }
        raw_close(fd);
        return b;
    }
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *b = NULL;
    {
        int n = 0;
        id3v2(f, NULL, &b, &n);
    }
    fclose(f);
    return b;
}
