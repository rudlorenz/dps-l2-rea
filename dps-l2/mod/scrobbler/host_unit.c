/*
 * host_unit.c - direct unit tests for the scrobbled helpers that the
 * scenario battery cannot reach cleanly: the tag/length parsers in tags.c,
 * track_length's per-format header readers in scrobbled.c, map_path/clean,
 * and minisql's newest-row reader (encodings, overflow records, multi-page
 * b-trees, journals, corruption).
 *
 * scrobbled.c is included with main renamed so its static helpers are
 * visible; minisql.c and tags.c are linked as usual.  Fixtures come from
 * unit_fixtures.py (run by host_test.sh).
 */
#define _GNU_SOURCE
#define main scrobbled_daemon_main
#include "scrobbled.c"
#undef main

static int fails;
#define T(cond, ...) do { \
    if (!(cond)) { fails++; printf("FAIL: " __VA_ARGS__); printf("  (%s:%d)\n", __FILE__, __LINE__); } \
} while (0)

static void fixture(char *dst, size_t n, const char *dir, const char *name)
{
    snprintf(dst, n, "%s/%s", dir, name);
}

static void test_paths_and_clean(void)
{
    char out[256];
    map_path("a:\\Music\\01.flac", out, sizeof out);
    T(!strcmp(out, "/mnt/sd_0/Music/01.flac"), "map_path a: -> /mnt/sd_0 (got '%s')", out);
    map_path("b:/Two/03.mp3", out, sizeof out);
    T(!strcmp(out, "/mnt/sd_1/Two/03.mp3"), "map_path b: (got '%s')", out);
    map_path("C:\\udisk.flac", out, sizeof out);
    T(!strcmp(out, "/mnt/udisk_0/udisk.flac"), "map_path c: case-insensitive (got '%s')", out);
    map_path("z:\\litegui\\x.png", out, sizeof out);
    T(!strcmp(out, "/usr/resource/litegui/x.png"), "map_path z: (got '%s')", out);
    map_path("/already/linux.wav", out, sizeof out);
    T(!strcmp(out, "/already/linux.wav"), "map_path absolute path unchanged (got '%s')", out);
    map_path("a:\\" "A\\B\\C", out, 10);
    T(strlen(out) == 9 && out[9] == 0, "map_path truncates safely (got '%s')", out);

    char s[] = "a\tb\nc\rd";
    clean(s, sizeof s);
    T(!strcmp(s, "a b c d"), "clean turns tabs/newlines into spaces (got '%s')", s);
    char d[] = "  a \t  b  ";
    clean(d, sizeof d);
    T(!strcmp(d, "a b"), "clean collapses whitespace runs and trims edges (got '%s')", d);
    char u[] = "a\xC3\xA9z";                 /* é, valid 2-byte */
    clean(u, sizeof u);
    T(!strcmp(u, "a\xC3\xA9z"), "valid UTF-8 passes through untouched");
    char v[16] = "a\377" "b";                 /* octal escapes: \xFFb would EAT the 'b' (greedy hex) */
    clean(v, sizeof v);
    T(!strcmp(v, "a\xEF\xBF\xBD" "b"), "a stray invalid byte becomes U+FFFD");
    char t[16] = "a\342\202" "b";             /* a truncated 3-byte sequence */
    clean(t, sizeof t);
    T(!strcmp(t, "a\xEF\xBF\xBD" "b"), "a truncated sequence is ONE U+FFFD, the valid byte after survives");
    char g[16] = "a\355\240\200" "b";         /* a lone (CESU-8) surrogate */
    clean(g, sizeof g);
    T(!strcmp(g, "a\xEF\xBF\xBD" "b"), "a surrogate sequence becomes one U+FFFD");
    char o[16] = "\300\257";                  /* the overlong '/' */
    clean(o, sizeof o);
    T(!strcmp(o, "\xEF\xBF\xBD"), "an overlong encoding becomes U+FFFD");
    char e4[16] = "a\364\220\200\200" "b";     /* > U+10FFFF */
    clean(e4, sizeof e4);
    T(!strcmp(e4, "a\xEF\xBF\xBD" "b"), "an out-of-range 4-byte sequence becomes U+FFFD");
    char em[16] = "\xF0\x9F\x8E\xB5";        /* U+1F3B5, valid 4-byte (musical note) */
    clean(em, sizeof em);
    T(!strcmp(em, "\xF0\x9F\x8E\xB5"), "a valid 4-byte sequence passes through");
    /* the bound: an all-invalid field (every byte -> a 3-byte U+FFFD)
     * truncates at the last whole sequence, never overflows its buffer */
    char big[24];
    memset(big, '\xFF', sizeof big - 1);
    big[sizeof big - 1] = 0;
    clean(big, sizeof big);
    T(strlen(big) == 21 && big[21] == 0 && big[22] == '\xFF',
      "a fully-invalid field truncates at the last whole U+FFFD in its buffer (len %zu)", strlen(big));
}

static void test_track_length(const char *dir)
{
    char p[512];
    fixture(p, sizeof p, dir, "tags.flac");
    T(track_length(p, 0, 0) == 123, "FLAC STREAMINFO length == 123");
    fixture(p, sizeof p, dir, "length.wav");
    T(track_length(p, 0, 0) == 7, "WAV fmt+data length == 7");
    fixture(p, sizeof p, dir, "length.dsf");
    T(track_length(p, 0, 0) == 10, "DSF fmt length == 10");
    fixture(p, sizeof p, dir, "length.dff");
    T(track_length(p, 0, 0) == 5, "DFF PROP/FS/CHNL length == 5");
    fixture(p, sizeof p, dir, "length_cbr.mp3");
    T(track_length(p, 0, 0) == 10, "MP3 CBR estimate == 10");
    fixture(p, sizeof p, dir, "length_xing.mp3");
    T(track_length(p, 0, 0) == 2, "MP3 Xing frame count == 2");
    fixture(p, sizeof p, dir, "length.m4a");
    T(track_length(p, 0, 0) == 12, "M4A mvhd duration == 12");
    fixture(p, sizeof p, dir, "tags.opus");
    T(track_length(p, 0, 0) == 12, "Ogg Opus granule/preskip == 12");
    fixture(p, sizeof p, dir, "tags.ogg");
    T(track_length(p, 0, 0) == 10, "Ogg Vorbis granule/rate == 10");
    T(track_length(p, 10000, 30000) == 20, "CUE begin/end ms -> 20 s");
    T(track_length(p, 30000, 10000) == 10, "CUE reversed range falls back to the file");
    T(track_length("/does/not/exist.flac", 0, 0) == -1, "missing file length == -1");
    fixture(p, sizeof p, dir, "corrupt.flac");
    T(track_length(p, 0, 0) == -1, "corrupt FLAC length == -1");
    fixture(p, sizeof p, dir, "truncated.mp3");
    T(track_length(p, 0, 0) == -1, "truncated MP3 length == -1");
    fixture(p, sizeof p, dir, "empty.flac");
    T(track_length(p, 0, 0) == -1, "empty file length == -1");
}

static void test_tags(const char *dir)
{
    char p[512];
    struct tags t;

    fixture(p, sizeof p, dir, "tags.flac");
    T(read_tags(p, &t) == 1, "FLAC tags found");
    T(!strcmp(t.artist, "Flac Artist") && !strcmp(t.title, "Flac Title") &&
      !strcmp(t.album, "Flac Album") && !strcmp(t.albumartist, "Flac AA"),
      "FLAC Vorbis fields (artist='%s' title='%s' album='%s' aa='%s')",
      t.artist, t.title, t.album, t.albumartist);
    T(t.track == 7, "FLAC TRACKNUMBER == 7 (got %d)", t.track);
    T(t.source && !strcmp(t.source, "FLAC"), "FLAC source (got '%s')", t.source ? t.source : "(null)");

    fixture(p, sizeof p, dir, "tags_tab.flac");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "Tab Artist") && !strcmp(t.title, "Line Title"),
      "tabs/newlines sanitized from tags (artist='%s' title='%s')", t.artist, t.title);

    fixture(p, sizeof p, dir, "tags.wav");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "Wav Artist") && !strcmp(t.title, "Wav Title") &&
      !strcmp(t.album, "Wav Album") && t.track == 4 &&
      t.source && !strcmp(t.source, "RIFF INFO"),
      "WAV LIST/INFO tags (artist='%s' title='%s' track=%d src='%s')",
      t.artist, t.title, t.track, t.source ? t.source : "(null)");

    fixture(p, sizeof p, dir, "tags_id3.wav");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "Björk") && !strcmp(t.title, "Id3 Title") &&
      t.source && !strcmp(t.source, "ID3v2.3"),
      "WAV id3 chunk tags (artist='%s' src='%s')", t.artist, t.source ? t.source : "(null)");

    fixture(p, sizeof p, dir, "tags_id3v23.mp3");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "Björk") && !strcmp(t.title, "Id3 Title") &&
      !strcmp(t.album, "Id3 Album") && t.track == 5 &&
      t.source && !strcmp(t.source, "ID3v2.3"),
      "MP3 ID3v2.3 UTF-16LE tags (artist='%s' album='%s' track=%d src='%s')",
      t.artist, t.album, t.track, t.source ? t.source : "(null)");

    fixture(p, sizeof p, dir, "tags_id3v24.mp3");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "V24 Artist") && !strcmp(t.title, "V24 Title") &&
      t.track == 9 && t.source && !strcmp(t.source, "ID3v2.4"),
      "MP3 ID3v2.4 UTF-16BE tags (artist='%s' track=%d src='%s')",
      t.artist, t.track, t.source ? t.source : "(null)");

    fixture(p, sizeof p, dir, "tags_id3v22.mp3");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "V22 Artist") && !strcmp(t.title, "V22 Title") &&
      !strcmp(t.album, "V22 Album") && t.track == 2 &&
      t.source && !strcmp(t.source, "ID3v2.2"),
      "MP3 ID3v2.2 tags (artist='%s' title='%s' src='%s')",
      t.artist, t.title, t.source ? t.source : "(null)");

    fixture(p, sizeof p, dir, "tags_id3v1.mp3");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "V1 Artist") && !strcmp(t.title, "V1 Title") &&
      t.track == 8 && t.source && !strcmp(t.source, "ID3v1"),
      "MP3 ID3v1 fallback (artist='%s' title='%s' track=%d src='%s')",
      t.artist, t.title, t.track, t.source ? t.source : "(null)");

    fixture(p, sizeof p, dir, "tags_apev2.wv");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "Ape Artist") && !strcmp(t.title, "Ape Title") &&
      !strcmp(t.album, "Ape Album") && t.source && !strcmp(t.source, "APEv2"),
      "APEv2 footer tags (artist='%s' title='%s' src='%s')",
      t.artist, t.title, t.source ? t.source : "(null)");

    fixture(p, sizeof p, dir, "tags.m4a");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "M4a Artist") && !strcmp(t.title, "M4a Title") &&
      !strcmp(t.album, "M4a Album") && t.track == 9 &&
      t.source && !strcmp(t.source, "MP4"),
      "M4A ilst tags (artist='%s' title='%s' track=%d src='%s')",
      t.artist, t.title, t.track, t.source ? t.source : "(null)");

    fixture(p, sizeof p, dir, "tags.dsf");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "Björk") && !strcmp(t.title, "Id3 Title") &&
      t.source && !strcmp(t.source, "ID3v2.3"),
      "DSF metadata-pointer ID3 tags (artist='%s')", t.artist);

    fixture(p, sizeof p, dir, "tags.dff");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "Björk") && !strcmp(t.title, "Id3 Title"),
      "DFF ID3 chunk tags (artist='%s')", t.artist);

    fixture(p, sizeof p, dir, "tags.opus");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "Opus Artist") && !strcmp(t.title, "Opus Title") &&
      t.length == 12 && t.source && !strcmp(t.source, "Opus tags"),
      "Ogg Opus tags + length (artist='%s' title='%s' len=%d src='%s')",
      t.artist, t.title, t.length, t.source ? t.source : "(null)");

    fixture(p, sizeof p, dir, "tags.ogg");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "Ogg Artist") && !strcmp(t.title, "Ogg Title") &&
      t.length == 10 && t.source && !strcmp(t.source, "Vorbis comment"),
      "Ogg Vorbis tags + length (artist='%s' title='%s' len=%d src='%s')",
      t.artist, t.title, t.length, t.source ? t.source : "(null)");

    fixture(p, sizeof p, dir, "03 - Some Artist - Some Title.flac");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "Some Artist") &&
      !strcmp(t.title, "Some Title") && t.track == 3 &&
      t.source && !strcmp(t.source, "file name"),
      "filename fallback with track number (artist='%s' title='%s' track=%d)",
      t.artist, t.title, t.track);

    fixture(p, sizeof p, dir, "Plain - Name.mp3");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "Plain") && !strcmp(t.title, "Name") &&
      t.track == 0 && t.source && !strcmp(t.source, "file name"),
      "empty MP3 filename fallback (artist='%s' title='%s')", t.artist, t.title);

    fixture(p, sizeof p, dir, "corrupt.flac");
    T(read_tags(p, &t) == 0 && !strcmp(t.title, "corrupt"), "corrupt FLAC: no crash, filename title '%s'", t.title);
    fixture(p, sizeof p, dir, "empty.flac");
    T(read_tags(p, &t) == 0 && !strcmp(t.title, "empty"), "empty file: no crash, filename title '%s'", t.title);
    fixture(p, sizeof p, dir, "truncated.mp3");
    T(read_tags(p, &t) == 0 && !strcmp(t.title, "truncated"), "truncated ID3: no crash, filename title '%s'", t.title);
    T(read_tags("/does/not/exist/Missing - Track.mp3", &t) == 1 &&
      !strcmp(t.artist, "Missing") && !strcmp(t.title, "Track"),
      "missing file still falls back to its filename (artist='%s' title='%s')", t.artist, t.title);

    /* ---- 207 §7.4: the tag-parser hard edges ---- */
    fixture(p, sizeof p, dir, "tags_unsync24.mp3");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "V\303\2772\303\2774 U"),
      "a v2.4 unsynchronised frame de-escapes FF 00 (artist='%s')", t.artist);
    fixture(p, sizeof p, dir, "tags_dli24.mp3");
    T(read_tags(p, &t) == 1 && !strcmp(t.title, "DliTitle"),
      "a v2.4 data-length indicator is skipped, the encoding byte stays aligned (title='%s')", t.title);
    fixture(p, sizeof p, dir, "tags_group23.mp3");
    T(read_tags(p, &t) == 1 && !strcmp(t.album, "Grouped Album"),
      "a v2.3 grouping byte is skipped (album='%s')", t.album);
    fixture(p, sizeof p, dir, "tags_unsync23.mp3");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "V\303\2772\303\2773 U"),
      "a v2.3 WHOLE-TAG unsynchronised frame de-escapes (artist='%s')", t.artist);
    fixture(p, sizeof p, dir, "tags_solo_sur.mp3");
    T(read_tags(p, &t) == 1 && !strcmp(t.artist, "A\xEF\xBF\xBD" "B"),
      "a lone high surrogate becomes U+FFFD, never CESU-8 (artist='%s')", t.artist);
    fixture(p, sizeof p, dir, "mp4_dlshort.m4a");
    T(read_tags(p, &t) == 0 && !strstr(t.title, "AAA"),
      "an ilst data box with dl < 16 reads nothing (the size_t underflow guard; the old reader copied garbage)");
    fixture(p, sizeof p, dir, "ogg_trunc.opus");
    T(track_length(p, 0, 0) == -1, "an Ogg page whose lacing table runs past the file -> -1");
}

static void check_text(struct ms_row *r, int col, const char *want, const char *what)
{
    const char *got = (col >= 0 && col < r->ncol) ? r->text[col] : "(no col)";
    T(got && !strcmp(got, want), "%s: got '%s', want '%s'", what, got ? got : "(null)", want);
}

static void test_minisql(const char *dir)
{
    char p[512];
    struct ms_row r;
    uint32_t cc;

    fixture(p, sizeof p, dir, "empty.db");
    cc = 0;
    memset(&r, 0, sizeof r);
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == 0, "empty table is valid data (rc 0)");
    T(cc != 0, "empty table updates the change counter");

    fixture(p, sizeof p, dir, "basic.db");
    cc = 0;
    memset(&r, 0, sizeof r);
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == 1, "basic newest row read");
    T(r.rowid == 2, "basic newest rowid == 2 (got %lld)", (long long)r.rowid);
    check_text(&r, 1, "a:\\two.flac", "basic path");
    check_text(&r, 2, "Two", "basic name");
    check_text(&r, 3, "Alb2", "basic album");
    check_text(&r, 4, "Art2", "basic artist");
    T(r.ival[9] == 1000 && r.ival[10] == 65000, "basic begin/end ints (got %lld/%lld)",
      (long long)r.ival[9], (long long)r.ival[10]);
    ms_free_row(&r);
    uint32_t same = cc;
    memset(&r, 0, sizeof r);
    T(ms_newest_row(p, "HISTORY_TABLE", &same, &r) == 0, "unchanged change counter returns 0");
    T(same == cc, "unchanged call leaves the counter intact");
    memset(&r, 0, sizeof r);
    T(ms_newest_row(p, "HISTORY_TABLE", NULL, &r) == 1, "NULL change-counter pointer still reads");
    ms_free_row(&r);

    /* counter collision: a cp-style replacement with an IDENTICAL SQLite
     * change counter but a different page count must be detected, not read
     * back as "unchanged" (the cookie folds the page count in) */
    fixture(p, sizeof p, dir, "collide_small.db");
    cc = 0; memset(&r, 0, sizeof r);
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == 1, "collide small read");
    ms_free_row(&r);
    fixture(p, sizeof p, dir, "collide_big.db");
    memset(&r, 0, sizeof r);
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == 1,
      "same change counter + different page count detected (rc 1)");
    ms_free_row(&r);

    fixture(p, sizeof p, dir, "utf16le.db");
    cc = 0; memset(&r, 0, sizeof r);
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == 1, "UTF-16LE DB read");
    check_text(&r, 4, "Björk 東京", "UTF-16LE artist -> UTF-8");
    ms_free_row(&r);

    fixture(p, sizeof p, dir, "utf16be.db");
    cc = 0; memset(&r, 0, sizeof r);
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == 1, "UTF-16BE DB read");
    check_text(&r, 4, "Björk 東京", "UTF-16BE artist -> UTF-8");
    ms_free_row(&r);

    fixture(p, sizeof p, dir, "overflow.db");
    cc = 0; memset(&r, 0, sizeof r);
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == 1, "overflow-record DB read");
    {
        char want[4096];
        snprintf(want, sizeof want, "%s", "A");
        for (int i = 1; i < 3000; i++) strcat(want, "A");
        strcat(want, " end");
        check_text(&r, 4, want, "overflow artist reassembled");
    }
    check_text(&r, 1, "a:\\big.flac", "overflow path");
    ms_free_row(&r);

    fixture(p, sizeof p, dir, "multipage.db");
    cc = 0; memset(&r, 0, sizeof r);
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == 1, "multi-page b-tree DB read");
    T(r.rowid == 400, "multi-page newest rowid == 400 (got %lld)", (long long)r.rowid);
    check_text(&r, 2, "Row 400", "multi-page name");
    check_text(&r, 4, "Artist 4", "multi-page artist");
    ms_free_row(&r);

    fixture(p, sizeof p, dir, "nulls.db");
    cc = 0; memset(&r, 0, sizeof r);
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == 1, "NULL-text row read");
    T(r.ncol >= 11 && r.text[4] == NULL, "NULL artist stays NULL (no crash)");
    T(r.ival[9] == 5 && r.ival[10] == 7, "NULL-text row begin/end ints");
    ms_free_row(&r);

    fixture(p, sizeof p, dir, "journal.db");
    cc = 0; memset(&r, 0, sizeof r);
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == -1, "existing -journal -> busy (-1)");
    fixture(p, sizeof p, dir, "notable.db");
    cc = 0;
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == -1, "missing table -> -1");
    fixture(p, sizeof p, dir, "corrupt.db");
    cc = 0;
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == -1, "corrupt DB -> -1");
    T(ms_newest_row("/does/not/exist.sqlite", "HISTORY_TABLE", &cc, &r) == -1, "missing DB -> -1");

    /* 207 §7.4: the malformed-DB guards - each fixture patches one on-page
     * field hostile; every one is rejected cleanly (before the bounds
     * checks these were heap overreads; the ASan battery proves them) */
    fixture(p, sizeof p, dir, "bad_ncell.db");
    cc = 0;
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == -1, "a 0xFFFF cell count is rejected (pointer-array overread guard)");
    cc = 0;
    T(ms_newest_row(p, "NO_SUCH_TABLE", &cc, &r) == -1,
      "a 0xFFFF cell count is rejected on the full master scan too (the overread path: the table is never found)");
    fixture(p, sizeof p, dir, "bad_cellptr.db");
    cc = 0;
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == -1, "a cell pointer past the page is rejected");
    fixture(p, sizeof p, dir, "bad_usable.db");
    cc = 0;
    T(ms_newest_row(p, "HISTORY_TABLE", &cc, &r) == -1, "usable < 480 (a huge reserved-bytes field) is rejected");
}

static void put_file(const char *path, const char *txt)
{
    FILE *f = fopen(path, "w");
    if (f) { fputs(txt, f); fclose(f); }
}

static int file_is(const char *path, const char *txt)
{
    size_t n; char *b = slurp(path, &n);
    if (!b) return 0;
    int ok = n == strlen(txt) && !memcmp(b, txt, n);
    free(b);
    return ok;
}

/* 207 §7.3: the pending queue's hard edges - the torn-line trim, the
 * tail rewrite (the delivery remainder / bound trim's primitive), the
 * drop-oldest bound, and the streamed delivery (header-once, unlink on
 * success, torn tail stays queued). */
static void test_pending_queue(const char *dir)
{
    char q[512], sd[512];
    fixture(q, sizeof q, dir, "q.pending");
    unlink(q);

    /* the torn-trailing-line trim (a power loss mid-append) */
    put_file(q, "aa\nbb\ncc");
    pend_trim_torn(q);
    T(file_is(q, "aa\nbb\n"), "torn trim keeps the whole lines");
    put_file(q, "abc");                      /* no newline at all */
    pend_trim_torn(q);
    T(file_is(q, ""), "a fully torn queue is emptied");
    put_file(q, "aa\nbb\n");                 /* already whole */
    pend_trim_torn(q);
    T(file_is(q, "aa\nbb\n"), "whole-line files are untouched");
    unlink(q);
    pend_trim_torn(q);                       /* absent: a no-op */
    T(stat(q, &(struct stat){0}) != 0, "an absent queue stays absent");

    /* the tail rewrite: pend[off..end), atomic temp+rename */
    put_file(q, "aa\nbb\ncc\n");
    T(pend_rewrite_tail(q, 3) == 0 && file_is(q, "bb\ncc\n"), "rewrite tail from a line boundary");
    T(pend_rewrite_tail(q, 0) == 0 && file_is(q, "bb\ncc\n"), "rewrite tail from 0 copies whole");
    unlink(q);

    /* the drop-oldest bound: past PEND_MAX_BYTES keep the newest half,
     * whole lines only, the oldest line gone, the newest line kept */
    {
        FILE *f = fopen(q, "w");
        T(f, "bound: queue open");
        char line[64];
        long total = 0;
        int i = 0;
        while (total <= PEND_MAX_BYTES) {
            int n = snprintf(line, sizeof line, "L%06d\tx\n", i++);
            fputs(line, f);
            total += n;
        }
        fclose(f);
        snprintf(line, sizeof line, "L%06d\tx\n", i - 1);   /* the newest line */
        pend_bound(q);
        size_t n; char *b = slurp(q, &n);
        T(b && n < (size_t)total && n > PEND_MAX_BYTES / 4,
          "the bound trims to roughly the newest half (got %zu of %ld)", n, total);
        int ok = b && n > 0 && b[0] == 'L' && b[n - 1] == '\n';
        T(ok, "the trimmed queue holds whole lines only");
        T(b && !memcmp(b + n - strlen(line), line, strlen(line)),
          "the bound keeps the NEWEST line");
        /* the oldest line must be gone (dropped), not the newest */
        char first[32];
        snprintf(first, sizeof first, "L%06d", 0);
        T(b && !memmem(b, n, first, strlen(first)), "the bound drops the OLDEST lines");
        free(b);
        unlink(q);
    }

    /* the streamed delivery: header once, queue unlinked on success */
    {
        char lp[512];
        fixture(sd, sizeof sd, dir, "sdlog.timeless");
        fixture(lp, sizeof lp, dir, "sdlog");   /* flush_one appends ".timeless" */
        unlink(sd);
        log_path = lp;
        put_file(q, "l1\nl2\n");
        T(flush_one(q, ".scrobbler-timeless.log", HDR_TIMELESS) == 1, "delivery returns 1");
        T(stat(q, &(struct stat){0}) != 0, "a fully delivered queue is removed");
        char want[1024];
        snprintf(want, sizeof want, "%sl1\nl2\n", HDR_TIMELESS);
        T(file_is(sd, want), "the SD log holds the header once plus the lines");
        put_file(q, "l3\n");                     /* a second batch: no second header */
        T(flush_one(q, ".scrobbler-timeless.log", HDR_TIMELESS) == 1, "second delivery returns 1");
        snprintf(want, sizeof want, "%sl1\nl2\nl3\n", HDR_TIMELESS);
        T(file_is(sd, want), "the header is written only when the log is fresh");

        /* a torn trailing line is never delivered; 207: it is discarded AT the delivery, not kept for the
         * startup trim - a later append onto the kept torn bytes would
         * concatenate into one corrupt line */
        put_file(q, "l4\ntorn");
        T(flush_one(q, ".scrobbler-timeless.log", HDR_TIMELESS) == 1, "a queue with a torn tail delivers its lines");
        T(stat(q, &(struct stat){0}) != 0, "the whole queue is removed (the torn tail discarded at delivery)");
        snprintf(want, sizeof want, "%sl1\nl2\nl3\nl4\n", HDR_TIMELESS);
        T(file_is(sd, want), "the torn tail itself never reached the SD log");

        /* an oversized line (legacy garbage, > PEND_LINE_MAX): every byte
         * is delivered AND counted durable - the old code never counted
         * the oversized chunks in `durable`, so st_size never matched and
         * the tail rewrite re-queued the oversized line at a wrong
         * offset (a duplicate re-delivery path) */
        {
            static char big[PEND_LINE_MAX + PEND_LINE_MAX / 2];
            memset(big, 'x', sizeof big - 2);
            big[sizeof big - 2] = '\n';
            big[sizeof big - 1] = 0;
            FILE *f = fopen(q, "w");
            T(f != NULL, "the oversized fixture opens");
            if (f) { fputs("a\n", f); fputs(big, f); fputs("b\n", f); fclose(f); }
            FILE *sf0 = fopen(sd, "r");
            long s0 = sf0 ? (fseek(sf0, 0, SEEK_END), ftell(sf0)) : -1;
            if (sf0) fclose(sf0);
            /* the delivery log distinguishes the two success paths: the
             * FULL-consumption path logs a clean "delivered ... -> ...";
             * the mismatch path would claim "a torn trailing line
             * discarded" - bogus for a queue whose last byte IS '\n'.
             * With the oversized chunks uncounted (the old bug), durable
             * never reaches st_size and the bogus branch fires. */
            snprintf(stat_log, sizeof stat_log, "%s/unitlog", dir);
            unlink(stat_log);
            T(flush_one(q, ".scrobbler-timeless.log", HDR_TIMELESS) == 1,
              "an oversized line is delivered whole (best effort)");
            T(stat(q, &(struct stat){0}) != 0,
              "the queue is fully consumed (durable == st_size: the oversized bytes count)");
            {
                size_t n; char *b = slurp(stat_log, &n);
                T(b && memmem(b, n, "delivered ", 10) != NULL,
                  "the FULL-consumption path logged the clean delivery line");
                T(!b || memmem(b, n, "torn trailing line discarded", 27) == NULL,
                  "no bogus torn-tail discard for a fully-consumed oversized queue");
                free(b);
            }
            FILE *sf = fopen(sd, "r");
            long sgot = sf ? (fseek(sf, 0, SEEK_END), ftell(sf)) : -1;
            if (sf) fclose(sf);
            long swant = s0 + 2 + (long)(sizeof big - 1) + 2;
            T(sgot == swant,
              "the SD log grew by exactly a + the oversized line + b (got %ld want %ld)",
              sgot, swant);
        }

        /* a delivery failure keeps the whole queue (nothing confirmed):
         * the SD log path is a directory -> the append cannot even open */
        unlink(sd);
        if (mkdir(sd, 0755) == 0) {
            put_file(q, "l5\nl6\n");
            T(flush_one(q, ".scrobbler-timeless.log", HDR_TIMELESS) == -1, "an unopenable SD log fails");
            T(file_is(q, "l5\nl6\n"), "the queue is untouched on a delivery failure");
            rmdir(sd);
        }
        log_path = NULL;
    }
    unlink(q);
}

/* 207 §7.2: the tag-merge rule in newest() - tags are read whenever
 * artist OR title is missing (and for the track number, which the DB
 * schema does not carry), then ONLY the missing fields are filled: a
 * valid DB value is never overwritten, an empty tag field never replaces
 * anything, and in folder playback a real tag title beats the file name
 * the player stores in the title column. */
static void test_tag_merge(const char *dir)
{
    char p[512];
    struct track t;
    const char *save_db = db_path;

    /* artist present, title missing: the gap fills from the tags, the
     * DB's own artist/album are never overwritten */
    fixture(p, sizeof p, dir, "merge_gap.db");
    db_path = p;
    change_counter = 0;
    T(newest(&t) == 1, "merge_gap: the row reads");
    T(t.artist[0] && !strcmp(t.artist, "DbArtist"), "the DB artist is kept (never overwritten)");
    T(!strcmp(t.title, "Flac Title"), "the missing title is filled from the tags");
    T(!strcmp(t.album, "DbAlbum"), "the DB album is kept (never overwritten)");
    T(t.trk == 7, "the track number is filled from the tags (the DB schema carries none)");
    T(t.source && !strcmp(t.source, "player database"), "a DB-sourced row keeps its source");

    /* folder playback (artist empty): the tag title beats the DB's
     * file-name title, and artist/album/trk come from the tags */
    fixture(p, sizeof p, dir, "merge_folder.db");
    db_path = p;
    change_counter = 0;
    T(newest(&t) == 1, "merge_folder: the row reads");
    T(!strcmp(t.artist, "Flac Artist"), "folder: the tag artist fills the empty DB artist");
    T(!strcmp(t.title, "Flac Title"), "folder: the tag title beats the stored file name");
    T(!strcmp(t.album, "Flac Album"), "folder: the tag album fills the empty DB album");
    T(t.trk == 7, "folder: the track number from the tags");
    T(t.source && strcmp(t.source, "player database") != 0, "folder: the source names the tags");

    /* folder playback with an UNREADABLE file: read_tags' last-resort
     * file-name parse supplies the title (the DB's file-name title is
     * replaced by the cleaner derived one, exactly like the old code),
     * the artist stays empty - the row skips downstream - and no tag
     * field ever blanks anything */
    fixture(p, sizeof p, dir, "merge_nofile.db");
    db_path = p;
    change_counter = 0;
    T(newest(&t) == 1, "merge_nofile: the row reads");
    T(!strcmp(t.title, "missing"), "no tags: the file-name-derived title stands in");
    T(!t.artist[0], "no tags: the artist stays empty (the row skips downstream)");
    T(t.source && !strcmp(t.source, "file name"), "no tags: the source names the file-name parse");

    /* nothing missing except the (schema-absent) track number: tags are
     * read but merge ONLY gaps - no valid DB value is ever touched,
     * even when every tag field is empty or file-name-derived */
    fixture(p, sizeof p, dir, "merge_keep.db");
    db_path = p;
    change_counter = 0;
    T(newest(&t) == 1, "merge_keep: the row reads");
    T(!strcmp(t.artist, "DbArtist") && !strcmp(t.title, "DbTitle") &&
      !strcmp(t.album, "DbAlbum"),
      "a complete DB row is never overwritten by tag reads");
    T(t.trk == 0, "no track number is invented when the file has none");
    T(t.source && !strcmp(t.source, "player database"), "the source stays the database");

    db_path = save_db;
}

static void test_detection_and_state(const char *dir)
{
    char p[512];
    fixture(p, sizeof p, dir, "alsa_status");
    alsa_glob = p;
    put_file(p, "card: 0\nstate: RUNNING\n");
    T(alsa_running() == 1, "ALSA status RUNNING -> 1");
    put_file(p, "card: 0\nstate: PAUSED\n");
    T(alsa_running() == 0, "ALSA status PAUSED -> 0");
    put_file(p, "card: 0\nstate: XRUN\n");
    T(alsa_running() == 0, "ALSA status XRUN -> 0");
    unlink(p);
    T(alsa_running() == -1, "no ALSA status files -> -1");

    fixture(p, sizeof p, dir, "irqs");
    irq_file = p;
    put_file(p,
             "           CPU0\n"
             " 12:         123  jz-asoc-aic-extra\n"
             " 13:         456  pdma_desc\n"
             " 14:         789  jz-asoc-aic\n"
             " 15:         999  pdma\n");
    unsigned long long v = 0;
    T(irq_count("jz-asoc-aic", &v) == 1 && v == 789,
      "irq_count exact action match rejects suffix false positives (got %llu)", v);
    T(irq_count("pdma_desc", &v) == 1 && v == 456, "irq_count pdma_desc (got %llu)", v);
    T(irq_count("pdma", &v) == 1 && v == 999, "irq_count pdma (got %llu)", v);
    T(irq_count("missing", &v) == 0, "irq_count unknown action -> 0");
    unlink(p);
    irq_file = "/proc/interrupts";
}

int main(int argc, char **argv)
{
    if (argc != 2) { fprintf(stderr, "usage: %s <fixture-dir>\n", argv[0]); return 2; }
    test_paths_and_clean();
    printf("== playback detection / state helpers ==\n");
    test_detection_and_state(argv[1]);
    printf("== track_length formats ==\n");
    test_track_length(argv[1]);
    printf("== read_tags formats/failure fallbacks ==\n");
    test_tags(argv[1]);
    printf("== minisql newest-row reader ==\n");
    test_minisql(argv[1]);
    printf("== the pending queue's hard edges (207 §7.3) ==\n");
    test_pending_queue(argv[1]);
    printf("== the tag-merge rule (207 §7.2) ==\n");
    test_tag_merge(argv[1]);
    if (fails) {
        printf("== %d HOST UNIT CHECK(S) FAILED ==\n", fails);
        return 1;
    }
    printf("== ALL HOST UNIT CHECKS PASSED ==\n");
    return 0;
}
