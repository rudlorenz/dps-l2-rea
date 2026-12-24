/*
 * minisql - read the max-rowid row of a rowid table straight from an SQLite3
 * database file (https://www.sqlite.org/fileformat2.html).  Read-only, no
 * locking: callers poll and treat any inconsistency as "busy, retry later".
 * Handles: any page size, reserved bytes, interior/leaf table b-trees,
 * overflow chains, UTF-8 / UTF-16LE / UTF-16BE text encodings.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include "minisql.h"

struct db { int fd; uint32_t psz, usable, npages; int enc; uint8_t *pg; };

static uint32_t be16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static int varint(const uint8_t *p, const uint8_t *end, int64_t *v)
{
    uint64_t x = 0;
    for (int i = 0; i < 9; i++) {
        if (p + i >= end) return -1;
        if (i == 8) { x = (x << 8) | p[i]; *v = (int64_t)x; return 9; }
        x = (x << 7) | (p[i] & 0x7f);
        if (!(p[i] & 0x80)) { *v = (int64_t)x; return i + 1; }
    }
    return -1;
}

static uint8_t *page(struct db *d, uint32_t n)
{
    if (n < 1 || n > d->npages) return NULL;
    if (pread(d->fd, d->pg, d->psz, (off_t)(n - 1) * d->psz) != (ssize_t)d->psz) return NULL;
    return d->pg;
}

/* 207 §7.4: pre-read validation.  Every on-page count/offset is hostile
 * until proven: the usable size must be a legal SQLite page (>= 480,
 * fileformat2 §1.6), a cell count must leave room for its pointer array
 * inside the page, and a cell/interior pointer must fall inside the
 * usable region BEFORE anything dereferences it.  All checks run before
 * the read they guard; a violation means "busy/corrupt - retry later",
 * the caller contract. */
static int ncell_fits(uint32_t ncell, uint32_t ptr_base, uint32_t usable)
{
    return (uint64_t)ncell * 2 + ptr_base <= usable;
}

/* collect the payload of a table-leaf cell (follows overflow pages) */
static uint8_t *payload(struct db *d, const uint8_t *cell, const uint8_t *pend, int64_t *rowid, int64_t *plen)
{
    if (cell >= pend) return NULL;
    int64_t P;
    int n = varint(cell, pend, &P); if (n < 0 || P < 0 || P > (1 << 24)) return NULL;
    cell += n;
    n = varint(cell, pend, rowid); if (n < 0) return NULL;
    cell += n;
    int64_t U = d->usable, X = U - 35, M = ((U - 12) * 32 / 255) - 23, K = M + ((P - M) % (U - 4));
    int64_t local = P <= X ? P : (K <= X ? K : M);
    if (local < 0 || cell + local > pend) return NULL;
    uint8_t *buf = malloc(P + 1);
    if (!buf) return NULL;
    memcpy(buf, cell, local);
    uint32_t ovf = 0;
    if (local < P) {
        if (cell + local + 4 > pend) { free(buf); return NULL; }  /* the overflow pointer */
        ovf = be32(cell + local);
    }
    int64_t got = local;
    int hops = 0;
    while (got < P) {
        uint8_t *o = page(d, ovf);
        if (!o || ++hops > 100000) { free(buf); return NULL; }
        int64_t take = P - got < U - 4 ? P - got : U - 4;
        memcpy(buf + got, o + 4, take);
        got += take;
        ovf = be32(o);
    }
    *plen = P;
    return buf;
}

/* rightmost leaf of a table b-tree -> payload of its last cell */
static uint8_t *last_row(struct db *d, uint32_t root, int64_t *rowid, int64_t *plen)
{
    uint32_t pn = root;
    for (int depth = 0; depth < 32; depth++) {
        uint8_t *p = page(d, pn);
        if (!p) return NULL;
        uint8_t *h = p + (pn == 1 ? 100 : 0);
        uint32_t ncell = be16(h + 3);
        if (h[0] == 0x05) { pn = be32(h + 8); continue; }       /* interior table: right-most child */
        if (h[0] != 0x0D || ncell == 0) return NULL;          /* leaf table */
        if (!ncell_fits(ncell, 8 + (pn == 1 ? 100 : 0), d->usable)) return NULL;   /* the pointer array must fit the page */
        uint32_t off = be16(h + 8 + 2 * (ncell - 1));
        if (off >= d->usable) return NULL;
        return payload(d, p + off, p + d->usable, rowid, plen);
    }
    return NULL;
}

static char *to_utf8(const uint8_t *s, int64_t n, int enc)
{
    char *o = malloc(n * 2 + 1), *q = o;            /* UTF-16 -> <= 1.5x, UTF-8 copy -> 1x */
    if (!o) return NULL;
    if (enc == 1) { memcpy(o, s, n); o[n] = 0; return o; }
    for (int64_t i = 0; i + 1 < n; i += 2) {
        uint32_t c = enc == 2 ? (s[i] | s[i + 1] << 8) : (s[i] << 8 | s[i + 1]);
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
            uint32_t c2 = enc == 2 ? (s[i + 2] | s[i + 3] << 8) : (s[i + 2] << 8 | s[i + 3]);
            if (c2 >= 0xDC00 && c2 < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00); i += 2; }
        }
        if (c < 0x80) *q++ = c;
        else if (c < 0x800) { *q++ = 0xC0 | c >> 6; *q++ = 0x80 | (c & 0x3F); }
        else if (c < 0x10000) { *q++ = 0xE0 | c >> 12; *q++ = 0x80 | ((c >> 6) & 0x3F); *q++ = 0x80 | (c & 0x3F); }
        else { *q++ = 0xF0 | c >> 18; *q++ = 0x80 | ((c >> 12) & 0x3F); *q++ = 0x80 | ((c >> 6) & 0x3F); *q++ = 0x80 | (c & 0x3F); }
    }
    *q = 0;
    return o;
}

static int decode(struct db *d, const uint8_t *rec, int64_t len, struct ms_row *r)
{
    const uint8_t *end = rec + len;
    int64_t hsz;
    int n = varint(rec, end, &hsz);
    if (n < 0 || hsz > len) return -1;
    const uint8_t *h = rec + n, *b = rec + hsz;
    r->ncol = 0;
    while (h < rec + hsz && r->ncol < MS_MAXCOL) {
        int64_t t;
        n = varint(h, rec + hsz, &t); if (n < 0) return -1;
        h += n;
        int i = r->ncol++;
        r->text[i] = NULL; r->ival[i] = 0;
        static const int isz[] = {0, 1, 2, 3, 4, 6, 8, 8, 0, 0};
        if (t <= 9) {
            int sz = isz[t];
            if (b + sz > end) return -1;
            if (t == 7) { b += 8; continue; }               /* float: unused */
            int64_t v = 0;
            if (sz) {
                uint64_t u = 0;
                for (int k = 0; k < sz; k++) u = (u << 8) | b[k];
                if (sz < 8 && (b[0] & 0x80)) u |= ~0ULL << (8 * sz);   /* sign-extend */
                v = (int64_t)u;
            }
            if (t == 8) v = 0;
            if (t == 9) v = 1;
            r->ival[i] = v; b += sz;
        } else if (t >= 12) {
            int64_t sz = (t - 12) / 2;
            if (b + sz > end) return -1;
            if (t & 1) r->text[i] = to_utf8(b, sz, d->enc);
            b += sz;
        } else return -1;
    }
    return 0;
}

void ms_free_row(struct ms_row *r)
{
    for (int i = 0; i < r->ncol; i++) free(r->text[i]), r->text[i] = NULL;
    r->ncol = 0;
}

int ms_newest_row(const char *dbfile, const char *table, uint32_t *cc, struct ms_row *out)
{
    char jn[512];
    snprintf(jn, sizeof jn, "%s-journal", dbfile);
    if (access(jn, F_OK) == 0) return -1;                       /* write in progress */

    struct db d = { .fd = open(dbfile, O_RDONLY) };
    if (d.fd < 0) return -1;
    uint8_t hdr[100];
    int rc = -1;
    uint8_t *rec = NULL;
    if (pread(d.fd, hdr, 100, 0) != 100 || memcmp(hdr, "SQLite format 3", 16)) goto out;
    uint32_t change = be32(hdr + 24);
    d.psz = be16(hdr + 16); if (d.psz == 1) d.psz = 65536;
    if (d.psz < 512 || (d.psz & (d.psz - 1))) goto out;
    d.usable = d.psz - hdr[20];
    if (d.usable < 480) goto out;               /* fileformat2 §1.6: the minimum */
    d.enc = be32(hdr + 56); if (d.enc < 1 || d.enc > 3) d.enc = 1;
    off_t fsz = lseek(d.fd, 0, SEEK_END);
    d.npages = fsz / d.psz;
    /* fold the page count into the change-counter cookie: a cp-style replace
     * (or a factory-reset DB recreation) can land on an identical SQLite
     * change counter, which the counter alone would misread as "unchanged".
     * Any replacement differing in size is detected by the fold.  The top bit
     * is forced set so the cookie can never be 0 - callers use 0 as "no
     * baseline yet" (real change/npages values never use that bit anyway). */
    uint32_t cookie = (change ^ d.npages) | 0x80000000u;
    if (cc && *cc == cookie) { rc = 0; goto out; }
    d.pg = malloc(d.psz);
    if (!d.pg) goto out;

    /* scan sqlite_master (page 1 tree) for the table's root page */
    uint32_t root = 0;
    uint32_t stack[64]; int sp = 0; stack[sp++] = 1;
    while (sp && !root) {
        uint32_t pn = stack[--sp];
        uint8_t *p = page(&d, pn);
        if (!p) goto out;
        uint8_t *h = p + (pn == 1 ? 100 : 0);
        uint32_t ncell = be16(h + 3);
        if (h[0] == 0x05) {
            if (!ncell_fits(ncell, 12 + (pn == 1 ? 100 : 0), d.usable) || sp + ncell + 1 > 64) goto out;
            stack[sp++] = be32(h + 8);
            for (uint32_t i = 0; i < ncell; i++) {
                uint32_t cptr = be16(h + 12 + 2 * i);
                if (cptr + 4 > d.usable) goto out;             /* the child pointer must fit the page */
                stack[sp++] = be32(p + cptr);
            }
            continue;
        }
        if (h[0] != 0x0D) goto out;
        if (!ncell_fits(ncell, 8 + (pn == 1 ? 100 : 0), d.usable)) goto out;
        uint8_t *copy = malloc(d.psz);           /* payload() reuses d.pg for overflow pages */
        if (!copy) goto out;
        memcpy(copy, p, d.psz);
        h = copy + (pn == 1 ? 100 : 0);
        for (uint32_t i = 0; i < ncell && !root; i++) {
            int64_t rid, plen;
            uint32_t cptr = be16(h + 8 + 2 * i);
            if (cptr >= d.usable) { free(copy); goto out; }    /* payload() re-checks, but the
                                                                 * varint cursor must start in-page */
            uint8_t *pl = payload(&d, copy + cptr, copy + d.usable, &rid, &plen);
            struct ms_row m = {0};
            if (pl && decode(&d, pl, plen, &m) == 0 && m.ncol >= 4 && m.text[0] && m.text[1] &&
                !strcmp(m.text[0], "table") && !strcmp(m.text[1], table))
                root = (uint32_t)m.ival[3];
            ms_free_row(&m);
            free(pl);
        }
        free(copy);
    }
    if (!root) goto out;

    /* 1.4: an EMPTY table is valid data ("nothing new"), not an error - the
     * 1.3 caller then mistook the first-ever row for the boot baseline and
     * silently ignored it (empty-history DBs, and every host test).  A leaf
     * root with zero cells = empty; anything else is last_row's problem. */
    {
        uint8_t *rp = page(&d, root);
        if (rp && rp[0] == 0x0D && be16(rp + 3) == 0) {
            if (cc) *cc = cookie;
            rc = 0;
            goto out;
        }
    }

    int64_t rowid, plen;
    rec = last_row(&d, root, &rowid, &plen);
    if (!rec) goto out;
    memset(out, 0, sizeof *out);
    if (decode(&d, rec, plen, out)) { ms_free_row(out); goto out; }
    out->rowid = rowid;
    if (cc) *cc = cookie;
    rc = 1;
out:
    free(rec);
    free(d.pg);
    close(d.fd);
    return rc;
}
