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
    clean(s);
    T(!strcmp(s, "a b c d"), "clean turns tabs/newlines into spaces (got '%s')", s);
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
}

static void put_file(const char *path, const char *txt)
{
    FILE *f = fopen(path, "w");
    if (f) { fputs(txt, f); fclose(f); }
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
    if (fails) {
        printf("== %d HOST UNIT CHECK(S) FAILED ==\n", fails);
        return 1;
    }
    printf("== ALL HOST UNIT CHECKS PASSED ==\n");
    return 0;
}
