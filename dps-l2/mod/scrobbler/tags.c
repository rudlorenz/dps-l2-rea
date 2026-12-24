/*
 * tags.c - streaming tag reader for scrobbled.
 *
 * hiby_player's HISTORY_TABLE has no tags for files played from the folder view:
 * name = file name, artist/album empty, path = "a:\dir\file.flac".  So the tags
 * are read from the file itself.  Everything is read in small pieces and big
 * fields (cover art) are skipped with fseek, never loaded (32 MB RAM box).
 *
 *   FLAC              VORBIS_COMMENT block
 *   Ogg Opus/Vorbis   OpusTags / vorbis comment packet (streamed across pages)
 *   MP3               ID3v2.2/2.3/2.4, then ID3v1
 *   M4A/MP4/ALAC      moov/udta/meta/ilst (©ART ©nam ©alb aART trkn)
 *   DSF               ID3v2 at the metadata pointer
 *   DFF               "ID3 " chunk
 *   WAV               "id3 " chunk, LIST/INFO (IART INAM IPRD ITRK)
 *   APE/WV/MPC/any    APEv2 footer at the end of the file
 *   fallback          file name "[NN. ]Artist - Title.ext"
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <ctype.h>
#include "tags.h"

#define MAX_FIELD 4096          /* text fields longer than this are skipped */

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[3] << 24 | p[2] << 16 | p[1] << 8 | p[0]; }
static uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p + 4) << 32 | le32(p); }
static uint32_t syncsafe(const uint8_t *p) { return (p[0] & 0x7f) << 21 | (p[1] & 0x7f) << 14 | (p[2] & 0x7f) << 7 | (p[3] & 0x7f); }

void map_path(const char *in, char *out, size_t outsz)
{
    const char *pre = NULL;
    if (in[0] && in[1] == ':' && (in[2] == '\\' || in[2] == '/')) {
        switch (tolower((unsigned char)in[0])) {
        case 'a': pre = "/mnt/sd_0/"; break;
        case 'b': pre = "/mnt/sd_1/"; break;
        case 'c': pre = "/mnt/udisk_0/"; break;
        case 'z': pre = "/usr/resource/"; break;
        }
    }
    size_t j = 0;
    if (pre) { j = snprintf(out, outsz, "%s", pre); in += 3; }
    for (; *in && j + 1 < outsz; in++) out[j++] = *in == '\\' ? '/' : *in;
    out[j < outsz ? j : outsz - 1] = 0;
}

/* ------------------------------------------------------------- text helpers */

static void put_utf8(char **o, char *end, uint32_t c)
{
    char *p = *o;
    if (c < 0x80) { if (p + 1 > end) return; *p++ = c; }
    else if (c < 0x800) { if (p + 2 > end) return; *p++ = 0xC0 | c >> 6; *p++ = 0x80 | (c & 0x3F); }
    else if (c < 0x10000) { if (p + 3 > end) return; *p++ = 0xE0 | c >> 12; *p++ = 0x80 | (c >> 6 & 0x3F); *p++ = 0x80 | (c & 0x3F); }
    else { if (p + 4 > end) return; *p++ = 0xF0 | c >> 18; *p++ = 0x80 | (c >> 12 & 0x3F); *p++ = 0x80 | (c >> 6 & 0x3F); *p++ = 0x80 | (c & 0x3F); }
    *o = p;
}

/* set dst (if still empty) from n bytes in encoding enc: 0 latin1, 1 UTF-16 BOM, 2 UTF-16BE, 3 UTF-8;
 * only the first of several NUL-separated values (ID3v2.4) is used */
static void set_text(char *dst, const uint8_t *s, size_t n, int enc)
{
    if (dst[0]) return;
    char *o = dst, *end = dst + TAG_LEN - 1;
    if (enc == 1 || enc == 2) {
        int be = enc == 2;
        size_t i = 0;
        if (n >= 2 && s[0] == 0xFF && s[1] == 0xFE) { be = 0; i = 2; }
        else if (n >= 2 && s[0] == 0xFE && s[1] == 0xFF) { be = 1; i = 2; }
        for (; i + 1 < n; i += 2) {
            uint32_t c = be ? (s[i] << 8 | s[i + 1]) : (s[i + 1] << 8 | s[i]);
            if (!c) break;
            if (c >= 0xD800 && c < 0xDC00) {         /* 207 §7.4: a surrogate must be a
                                                      * pair - a lone one becomes U+FFFD,
                                                      * never CESU-8 garbage */
                int paired = 0;
                if (i + 3 < n) {
                    uint32_t c2 = be ? (s[i + 2] << 8 | s[i + 3]) : (s[i + 3] << 8 | s[i + 2]);
                    if (c2 >= 0xDC00 && c2 < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00); i += 2; paired = 1; }
                }
                if (!paired) c = 0xFFFD;
            } else if (c >= 0xDC00 && c < 0xE000) {
                c = 0xFFFD;                           /* a lone low surrogate */
            }
            put_utf8(&o, end, c);
        }
    } else if (enc == 0) {
        for (size_t i = 0; i < n && s[i]; i++) put_utf8(&o, end, s[i]);
    } else {
        for (size_t i = 0; i < n && s[i] && o < end; i++) *o++ = s[i];
    }
    *o = 0;
    /* trim, and no tabs/newlines (log format) */
    for (char *p = dst; *p; p++) if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
    size_t l = strlen(dst);
    while (l && dst[l - 1] == ' ') dst[--l] = 0;
    char *b = dst; while (*b == ' ') b++;
    if (b != dst) memmove(dst, b, strlen(b) + 1);
}

static void set_track(struct tags *t, const char *s)
{
    if (!t->track) t->track = atoi(s);
}

/* KEY=value (Vorbis comment / APEv2 keys, case-insensitive) */
static void field(struct tags *t, const char *key, const uint8_t *val, size_t n, int enc)
{
    if (!strcasecmp(key, "ARTIST")) set_text(t->artist, val, n, enc);
    else if (!strcasecmp(key, "TITLE")) set_text(t->title, val, n, enc);
    else if (!strcasecmp(key, "ALBUM")) set_text(t->album, val, n, enc);
    else if (!strcasecmp(key, "ALBUMARTIST") || !strcasecmp(key, "ALBUM ARTIST")) set_text(t->albumartist, val, n, enc);
    else if (!strcasecmp(key, "TRACKNUMBER") || !strcasecmp(key, "TRACK")) {
        char b[16]; size_t m = n < 15 ? n : 15; memcpy(b, val, m); b[m] = 0; set_track(t, b);
    }
}

/* ---------------------------------------------------- byte source (flat/ogg) */

struct src {
    FILE *f;
    int ogg;                    /* 1: bytes of one Ogg packet, across pages */
    long left;                  /* flat: bytes left in the region */
    uint8_t lace[255];
    int nseg, seg;              /* ogg: segments in page, current segment index */
    int segleft;                /* ogg: bytes left in current segment */
    int end;                    /* ogg: packet finished */
};

static int ogg_page(struct src *s)
{
    uint8_t h[27];
    if (fread(h, 1, 27, s->f) != 27 || memcmp(h, "OggS", 4)) return -1;
    s->nseg = h[26];
    if (fread(s->lace, 1, s->nseg, s->f) != (size_t)s->nseg) return -1;
    s->seg = 0;
    s->segleft = s->nseg ? s->lace[0] : 0;
    return 0;
}

/* read (dst) or skip (dst NULL) n bytes; returns bytes done */
static size_t src_get(struct src *s, uint8_t *dst, size_t n)
{
    if (!s->ogg) {
        if ((long)n > s->left) n = s->left;
        size_t r = dst ? fread(dst, 1, n, s->f) : (fseek(s->f, n, SEEK_CUR) ? 0 : n);
        s->left -= r;
        return r;
    }
    size_t done = 0;
    while (done < n && !s->end) {
        if (s->segleft == 0) {
            /* current segment exhausted: packet ends if its lacing value < 255 */
            if (s->seg < s->nseg && s->lace[s->seg] < 255) { s->end = 1; break; }
            s->seg++;
            if (s->seg >= s->nseg) { if (ogg_page(s)) { s->end = 1; break; } }
            else s->segleft = s->lace[s->seg];
            continue;
        }
        size_t k = n - done < (size_t)s->segleft ? n - done : (size_t)s->segleft;
        size_t r = dst ? fread(dst + done, 1, k, s->f) : (fseek(s->f, k, SEEK_CUR) ? 0 : k);
        if (r != k) { s->end = 1; break; }
        done += k; s->segleft -= k;
    }
    return done;
}

static void src_next_packet(struct src *s)      /* skip to the start of the next packet */
{
    while (!s->end) src_get(s, NULL, 65536);
    s->end = 0;
    if (s->segleft == 0 && s->seg < s->nseg && s->lace[s->seg] < 255) {
        s->seg++;
        if (s->seg >= s->nseg) { if (ogg_page(s)) s->end = 1; }
        else s->segleft = s->lace[s->seg];
    }
}

/* Vorbis comment body (after any "OpusTags"/"\3vorbis" magic) */
static void vorbis_comment(struct src *s, struct tags *t, const char *src_name)
{
    uint8_t b4[4];
    if (src_get(s, b4, 4) != 4) return;
    src_get(s, NULL, le32(b4));                     /* vendor */
    if (src_get(s, b4, 4) != 4) return;
    uint32_t cnt = le32(b4);
    static uint8_t buf[MAX_FIELD + 1];
    for (uint32_t i = 0; i < cnt && i < 10000; i++) {
        if (src_get(s, b4, 4) != 4) return;
        uint32_t len = le32(b4);
        if (len > MAX_FIELD) { if (src_get(s, NULL, len) != len) return; continue; }
        if (src_get(s, buf, len) != len) return;
        buf[len] = 0;
        uint8_t *eq = memchr(buf, '=', len);
        if (!eq) continue;
        *eq = 0;
        field(t, (char *)buf, eq + 1, len - (eq + 1 - buf), 3);
    }
    if (t->artist[0] || t->title[0]) t->source = src_name;
}

/* ----------------------------------------------------------------- formats */

static void tags_flac(FILE *f, struct tags *t)
{
    uint8_t h[4];
    if (fread(h, 1, 4, f) != 4 || memcmp(h, "fLaC", 4)) return;
    for (int i = 0; i < 64 && fread(h, 1, 4, f) == 4; i++) {
        long len = h[1] << 16 | h[2] << 8 | h[3];
        if ((h[0] & 0x7f) == 4) {
            struct src s = { .f = f, .left = len };
            vorbis_comment(&s, t, "FLAC");
            return;
        }
        if (h[0] & 0x80) return;                    /* last block */
        fseek(f, len, SEEK_CUR);
    }
}

static void tags_ogg(FILE *f, struct tags *t)
{
    struct src s = { .f = f, .ogg = 1 };
    if (ogg_page(&s)) return;
    uint8_t m[8];
    if (src_get(&s, m, 8) != 8) return;
    int opus = !memcmp(m, "OpusHead", 8), vorbis = !memcmp(m, "\x01vorbis", 7);
    if (!opus && !vorbis) return;
    src_next_packet(&s);
    if (src_get(&s, m, opus ? 8 : 7) != (opus ? 8u : 7u)) return;
    if (opus ? memcmp(m, "OpusTags", 8) : memcmp(m, "\x03vorbis", 7)) return;
    vorbis_comment(&s, t, opus ? "Opus tags" : "Vorbis comment");
}

int len_ogg(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    uint8_t h[27 + 255 + 32];
    int len = -1;
    size_t n = fread(h, 1, sizeof h, f);
    if (n < 27 || memcmp(h, "OggS", 4)) { fclose(f); return -1; }
    /* 207 §7.4: the lacing-scaled header must be fully present before the
     * magic checks read it (a truncated page used to read uninitialized
     * stack bytes past the short read) */
    if (n < 27u + h[26] + 8u) { fclose(f); return -1; }
    const uint8_t *p = h + 27 + h[26];
    uint32_t rate = 0, preskip = 0;
    if (!memcmp(p, "OpusHead", 8)) { rate = 48000; preskip = p[10] | p[11] << 8; }
    else if (!memcmp(p, "\x01vorbis", 7)) rate = le32(p + 12);
    if (rate) {
        /* last page: granule position = total samples */
        static uint8_t tail[65536];
        fseek(f, 0, SEEK_END);
        long sz = ftell(f), off = sz > (long)sizeof tail ? sz - (long)sizeof tail : 0;
        fseek(f, off, SEEK_SET);
        size_t n = fread(tail, 1, sizeof tail, f);
        for (long i = (long)n - 27; i >= 0; i--)
            if (!memcmp(tail + i, "OggS", 4)) {
                uint64_t g = le64(tail + i + 6);
                if (g != (uint64_t)-1 && g > preskip) { len = (int)((g - preskip) / rate); break; }
            }
    }
    fclose(f);
    return len;
}

/* ID3v2 at the current file position; returns 1 if a tag was found */
static int tags_id3v2(FILE *f, struct tags *t)
{
    uint8_t h[10];
    long base = ftell(f);
    if (fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4) { fseek(f, base, SEEK_SET); return 0; }
    int ver = h[3];
    long end = base + 10 + syncsafe(h + 6);
    if (ver >= 3 && (h[5] & 0x40)) {                /* extended header */
        uint8_t e[4];
        if (fread(e, 1, 4, f) != 4) return 0;
        fseek(f, (ver == 4 ? syncsafe(e) : be32(e) + 4) - 4, SEEK_CUR);
    }
    static uint8_t buf[MAX_FIELD];
    while (ftell(f) + (ver == 2 ? 6 : 10) <= end) {
        uint8_t fh[10];
        char id[5] = {0};
        uint32_t sz;
        if (ver == 2) {
            if (fread(fh, 1, 6, f) != 6 || !fh[0]) break;
            memcpy(id, fh, 3); sz = fh[3] << 16 | fh[4] << 8 | fh[5];
        } else {
            if (fread(fh, 1, 10, f) != 10 || !fh[0]) break;
            memcpy(id, fh, 4); sz = ver == 4 ? syncsafe(fh + 4) : be32(fh + 4);
        }
        if (sz == 0 || ftell(f) + (long)sz > end) break;
        /* 207 §7.4: frame flags.  A text frame behind a grouping byte or a
         * v2.4 data-length indicator must skip the prefix or the encoding
         * byte lands mid-payload; compressed/encrypted frames are skipped
         * (zlib/DRM is out of scope, and reading them raw mangles the
         * field); unsynchronised frames (v2.4 per-frame flag, v2.3's
         * whole-tag flag - whose frame sizes count the escaped bytes) are
         * de-escaped in the read buffer before parsing. */
        int skip_frame = 0, unsync = (ver == 3 && (h[5] & 0x80));
        size_t lead = 0;
        if (ver == 4) {
            uint8_t ff = fh[9];
            if (ff & 0x40) lead++;                     /* grouping */
            if ((ff & 0x08) || (ff & 0x04)) skip_frame = 1;   /* compression / encryption */
            if (ff & 0x02) unsync = 1;                 /* per-frame unsynchronisation */
            if (ff & 0x01) lead += 4;                  /* data-length indicator */
        } else if (ver == 3) {
            uint8_t ff = fh[8];                       /* 2.3: ONE flags byte (%ijk00000) -
                                                      * fh[9] is reserved/zero */
            if ((ff & 0x80) || (ff & 0x40)) skip_frame = 1;   /* compression / encryption */
            if (ff & 0x20) lead++;                     /* grouping */
        }
        char *dst = NULL; int trk = 0;
        if (!strcmp(id, "TPE1") || !strcmp(id, "TP1")) dst = t->artist;
        else if (!strcmp(id, "TIT2") || !strcmp(id, "TT2")) dst = t->title;
        else if (!strcmp(id, "TALB") || !strcmp(id, "TAL")) dst = t->album;
        else if (!strcmp(id, "TPE2") || !strcmp(id, "TP2")) dst = t->albumartist;
        else if (!strcmp(id, "TRCK") || !strcmp(id, "TRK")) trk = 1;
        if (skip_frame) { fseek(f, sz, SEEK_CUR); continue; }
        if ((dst || trk) && sz <= MAX_FIELD && sz > lead + 1) {
            if (fread(buf, 1, sz, f) != sz) break;
            if (unsync) {                              /* FF 00 -> FF, in place */
                size_t r = lead, w = lead;
                while (r < sz) {
                    buf[w++] = buf[r];
                    if (buf[r] == 0xFF && r + 1 < sz && buf[r + 1] == 0x00) r++;
                    r++;
                }
                sz = w;
            }
            if (sz <= lead + 1) { continue; }
            if (dst) set_text(dst, buf + lead + 1, sz - lead - 1, buf[lead]);
            else { char tb[TAG_LEN] = ""; set_text(tb, buf + lead + 1, sz - lead - 1, buf[lead]); set_track(t, tb); }
        } else fseek(f, sz, SEEK_CUR);
    }
    static char vs[3][8] = { "ID3v2.2", "ID3v2.3", "ID3v2.4" };
    if (t->artist[0] || t->title[0]) t->source = vs[ver - 2];
    fseek(f, end, SEEK_SET);
    return 1;
}

static void tags_id3v1(FILE *f, struct tags *t)
{
    uint8_t b[128];
    if (fseek(f, -128, SEEK_END) || fread(b, 1, 128, f) != 128 || memcmp(b, "TAG", 3)) return;
    set_text(t->title, b + 3, 30, 0);
    set_text(t->artist, b + 33, 30, 0);
    set_text(t->album, b + 63, 30, 0);
    if (!b[125] && b[126]) t->track = t->track ? t->track : b[126];
    if (!t->source && (t->artist[0] || t->title[0])) t->source = "ID3v1";
}

static void tags_apev2(FILE *f, struct tags *t)
{
    uint8_t ft[32];
    for (int k = 0; k < 2; k++) {                   /* footer at end, or before an ID3v1 tag */
        if (fseek(f, -32 - (k ? 128 : 0), SEEK_END) || fread(ft, 1, 32, f) != 32) return;
        if (!memcmp(ft, "APETAGEX", 8)) break;
        if (k) return;
    }
    uint32_t size = le32(ft + 12), cnt = le32(ft + 16);
    if (size < 32 || size > 16 * 1024 * 1024) return;
    fseek(f, -(long)size, SEEK_CUR);                /* items start: footer start - (size - 32) */
    static uint8_t buf[MAX_FIELD + 1];
    for (uint32_t i = 0; i < cnt && i < 1000; i++) {
        uint8_t ih[8];
        char key[256]; int kl = 0, c;
        if (fread(ih, 1, 8, f) != 8) return;
        uint32_t vl = le32(ih);
        while ((c = fgetc(f)) > 0 && kl < 255) key[kl++] = c;
        if (c < 0) return;
        key[kl] = 0;
        if (vl > MAX_FIELD || ((le32(ih + 4) >> 1) & 3) != 0) { fseek(f, vl, SEEK_CUR); continue; }   /* binary/long */
        if (fread(buf, 1, vl, f) != vl) return;
        field(t, key, buf, vl, 3);
    }
    if (!t->source && (t->artist[0] || t->title[0])) t->source = "APEv2";
}

/* MP4: walk to moov/udta/meta/ilst */
static void tags_mp4_box(FILE *f, long end, int depth, struct tags *t)
{
    uint8_t h[8];
    static uint8_t buf[MAX_FIELD];
    while (ftell(f) + 8 <= end && fread(h, 1, 8, f) == 8) {
        long pos = ftell(f) - 8;
        uint64_t sz = be32(h);
        if (sz == 1) { uint8_t l[8]; if (fread(l, 1, 8, f) != 8) return; sz = (uint64_t)be32(l) << 32 | be32(l + 4); }
        else if (sz == 0) sz = end - pos;
        /* 207 §7.4: compare in 64 bits BEFORE any (long)sz cast - on a
         * 32-bit target a >2GB largesize used to truncate through (long)
         * and walk straight past the guard */
        if (sz < 8 || sz > (uint64_t)(end - pos)) return;
        const uint8_t *ty = h + 4;
        if ((depth == 0 && !memcmp(ty, "moov", 4)) || (depth == 1 && !memcmp(ty, "udta", 4)) ||
            (depth == 3 && !memcmp(ty, "ilst", 4))) {
            tags_mp4_box(f, pos + sz, depth + 1, t);
        } else if (depth == 2 && !memcmp(ty, "meta", 4)) {
            fseek(f, 4, SEEK_CUR);                  /* version/flags */
            tags_mp4_box(f, pos + sz, 3, t);
        } else if (depth == 4 && sz - 8 <= MAX_FIELD) {   /* ilst item -> "data" box inside */
            size_t n = fread(buf, 1, sz - 8, f);
            if (n >= 16 && !memcmp(buf + 4, "data", 4)) {
                uint32_t dl = be32(buf);
                if (dl > n) dl = n;
                if (dl >= 16) {                     /* 207 §7.4: dl < 16 underflowed
                                                     * size_t below and read past buf */
                    const uint8_t *v = buf + 16; size_t vn = dl - 16;
                    if (!memcmp(ty, "\xa9" "ART", 4)) set_text(t->artist, v, vn, 3);
                    else if (!memcmp(ty, "\xa9" "nam", 4)) set_text(t->title, v, vn, 3);
                    else if (!memcmp(ty, "\xa9" "alb", 4)) set_text(t->album, v, vn, 3);
                    else if (!memcmp(ty, "aART", 4)) set_text(t->albumartist, v, vn, 3);
                    else if (!memcmp(ty, "trkn", 4) && vn >= 4 && !t->track) t->track = v[2] << 8 | v[3];
                }
            }
        }
        fseek(f, pos + sz, SEEK_SET);
    }
    if (depth == 0 && (t->artist[0] || t->title[0])) t->source = "MP4";
}

static void tags_dsf(FILE *f, struct tags *t)
{
    uint8_t h[28];
    if (fread(h, 1, 28, f) != 28 || memcmp(h, "DSD ", 4)) return;
    uint64_t meta = le64(h + 20);
    /* 207 §7.4: the 64-bit metadata pointer is hostile - on a 32-bit
     * target (long)meta truncates, so bound it by the file first */
    if (!meta) return;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (meta > (uint64_t)sz) return;
    if (!fseek(f, (long)meta, SEEK_SET)) tags_id3v2(f, t);
}

static void tags_dff(FILE *f, struct tags *t)
{
    uint8_t h[16], c[12];
    if (fread(h, 1, 16, f) != 16 || memcmp(h, "FRM8", 4)) return;
    while (fread(c, 1, 12, f) == 12) {
        uint64_t sz = (uint64_t)be32(c + 4) << 32 | be32(c + 8);
        long pos = ftell(f);
        if (!memcmp(c, "ID3 ", 4)) { tags_id3v2(f, t); return; }
        /* 207 §7.4: a chunk size that cannot be represented as a (32-bit)
         * seek offset ends the walk - skipping it is impossible there */
        if (sz > 0x7ffffffful) return;
        if (fseek(f, pos + (long)sz + (sz & 1), SEEK_SET)) return;
    }
}

static void tags_wav(FILE *f, struct tags *t)
{
    uint8_t h[12], c[8];
    static uint8_t buf[MAX_FIELD];
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4)) return;
    while (fread(c, 1, 8, f) == 8) {
        uint32_t sz = le32(c + 4);
        long pos = ftell(f);
        if (!memcmp(c, "id3 ", 4) || !memcmp(c, "ID3 ", 4)) tags_id3v2(f, t);
        else if (!memcmp(c, "LIST", 4) && sz >= 4) {
            uint8_t ty[4];
            if (fread(ty, 1, 4, f) == 4 && !memcmp(ty, "INFO", 4)) {
                while (ftell(f) + 8 <= pos + (long)sz && fread(c, 1, 8, f) == 8) {
                    uint32_t l = le32(c + 4);
                    long p2 = ftell(f);
                    if (l <= MAX_FIELD && fread(buf, 1, l, f) == l) {
                        if (!memcmp(c, "IART", 4)) set_text(t->artist, buf, l, 3);
                        else if (!memcmp(c, "INAM", 4)) set_text(t->title, buf, l, 3);
                        else if (!memcmp(c, "IPRD", 4)) set_text(t->album, buf, l, 3);
                        else if (!memcmp(c, "ITRK", 4)) { char b[16]; size_t m = l < 15 ? l : 15; memcpy(b, buf, m); b[m] = 0; set_track(t, b); }
                    }
                    fseek(f, p2 + l + (l & 1), SEEK_SET);
                }
                if (!t->source && (t->artist[0] || t->title[0])) t->source = "RIFF INFO";
            }
        }
        if (fseek(f, pos + sz + (sz & 1), SEEK_SET)) return;
    }
}

/* "[NN[.| -| ]]Artist - Title.ext" */
static void tags_filename(const char *path, struct tags *t)
{
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    char name[TAG_LEN];
    snprintf(name, sizeof name, "%s", b);
    char *dot = strrchr(name, '.');
    if (dot) *dot = 0;
    char *p = name;
    if (isdigit((unsigned char)p[0])) {             /* leading track number */
        char *q = p; while (isdigit((unsigned char)*q)) q++;
        if (*q == '.' || *q == ' ' || *q == '-' || *q == '_') {
            if (!t->track) t->track = atoi(p);
            while (*q == '.' || *q == ' ' || *q == '-' || *q == '_') q++;
            p = q;
        }
    }
    char *sep = strstr(p, " - ");
    if (sep && !t->artist[0]) {
        *sep = 0;
        set_text(t->artist, (uint8_t *)p, strlen(p), 3);
        p = sep + 3;
    }
    if (!t->title[0] && *p) set_text(t->title, (uint8_t *)p, strlen(p), 3);
    t->source = "file name";
}

int read_tags(const char *path, struct tags *t)
{
    memset(t, 0, sizeof *t);
    t->length = -1;
    FILE *f = fopen(path, "rb");
    const char *ext = strrchr(path, '.');
    ext = ext ? ext + 1 : "";
    if (f) {
        if (!strcasecmp(ext, "flac")) tags_flac(f, t);
        else if (!strcasecmp(ext, "opus") || !strcasecmp(ext, "ogg") || !strcasecmp(ext, "oga")) tags_ogg(f, t);
        else if (!strcasecmp(ext, "mp3") || !strcasecmp(ext, "mp2")) { tags_id3v2(f, t); if (!t->artist[0]) tags_apev2(f, t); if (!t->artist[0]) tags_id3v1(f, t); }
        else if (!strcasecmp(ext, "m4a") || !strcasecmp(ext, "mp4") || !strcasecmp(ext, "alac") || !strcasecmp(ext, "aac") || !strcasecmp(ext, "m4b")) {
            fseek(f, 0, SEEK_END); long e = ftell(f); fseek(f, 0, SEEK_SET);
            tags_mp4_box(f, e, 0, t);
        }
        else if (!strcasecmp(ext, "dsf")) tags_dsf(f, t);
        else if (!strcasecmp(ext, "dff")) tags_dff(f, t);
        else if (!strcasecmp(ext, "wav")) tags_wav(f, t);
        if (!t->artist[0] || !t->title[0]) tags_apev2(f, t);    /* APE, WV, MPC, TAK, ... */
        fclose(f);
    }
    if (!strcasecmp(ext, "opus") || !strcasecmp(ext, "ogg") || !strcasecmp(ext, "oga")) t->length = len_ogg(path);
    if (!t->artist[0] && t->albumartist[0]) snprintf(t->artist, sizeof t->artist, "%s", t->albumartist);
    if (!t->artist[0] || !t->title[0]) {
        const char *src = t->source;
        tags_filename(path, t);
        if (src && (t->artist[0] && t->title[0])) t->source = "tags + file name";
    }
    return t->artist[0] && t->title[0];
}
