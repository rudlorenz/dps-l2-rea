/*
 * scrobbled 1.7 - offline scrobbler for the Oriolus DPS-L2 (HiBy x30 platform)
 *
 * No player patching: hiby_player writes every track it opens into
 * HISTORY_TABLE of /data/usrlocal_media.db synchronously at track start
 * (lg_music_player_update_history_record -> lg_update_music_db_history_table
 * -> DELETE old row + INSERT, so a (re)started track always gets a new max
 * rowid).
 *
 * 1.7 (report §29.13): 1.6's absolute deadlines
 * fixed the 1.5 busy-spin but left three residuals, all traced
 * before the 206r4 flash.  (a) NEAR-THRESHOLD STORM: a paused (or DMA-quiet) pending
 * track one sample short of the 30 s rule was re-armed at
 * now+sample_gap() = now+remaining - a 1 ms poll loop with a
 * playing_now() /proc read every millisecond until the stall deadline.
 * A not-counting sample now re-arms at the full SAMPLE_MS (only a
 * COUNTING sample fires at the threshold crossing).  (b) PROBE EXPIRY
 * BLOCKED BY THE STALL: probe_expired was refreshed only inside the
 * sample path, so a stalled candidate-mode track never entered the 60 s
 * wall-clock fallback - it is refreshed in the housekeeping path too
 * now (the resume check rides the same tick).  (c) ACTIVE CADENCE: a
 * stalled track no longer holds the 5 s active housekeeping cadence
 * forever - the stall rides the 30 s idle tick (resume noticed within
 * one idle tick; the counting restarts at the resume either way, and
 * the wall-clock fallback keeps the worst case bounded).  Resume
 * accounting stays CONSERVATIVE by design: the stall and the
 * resume-to-tick interval are never counted (an undercount only - a
 * 5 s-granularity daemon cannot know the resume instant).
 *
 * 1.6 (report §29.13): the 1.5 scheduler busy-spun
 * at ~100% CPU for the ENTIRE pending period of a track - the poll
 * timeout's "wake early for the threshold" condition (now + want >=
 * t_sample, with want = min(remaining, SAMPLE_MS)) is a tautology
 * whenever remaining >= SAMPLE_MS, so poll() returned immediately in a
 * tight loop between samples; after a pause/stop before the 30 s rule the
 * same arithmetic spun INDEFINITELY (reproduced on host: ~100% CPU
 * playing and paused, 0% idle; the host battery masked it by compiling
 * with -DSAMPLE_MS=500).  1.6 arms the next sample at
 * last_sample + min(SAMPLE_MS, remaining) - a plain absolute deadline,
 * no "wake early" special case - and adds a STALL state: a pending
 * track with no playback progress for STALL_MS (default 15 s) stops
 * being sampled entirely (no per-remaining wakeups near the threshold
 * while paused); the housekeeping tick (5 s while active) watches for
 * the resume and restarts counting from the resume moment (the pause
 * is not counted, same as the sample path).
 *
 * 1.5 (report §29.9, device round 5): the 1.4 daemon ran but never noticed
 * tracks on the device.  The shipped MIPS binary passes the full pipeline
 * under qemu (inotify -> detection -> 30 s rule -> SD delivery), so the
 * device failure surfaces are (a) the device filesystem's inotify
 * delivery being dead while armed, or (b) the daemon dying on device
 * startup.  1.5 covers (a) with a WATCHDOG: newest() is polled at the
 * housekeeping cadence (5 s active / 30 s idle) even with inotify armed
 * - detection lag worst case one tick, wakeups unchanged (it piggybacks
 * existing ticks), and a "watchdog caught a DB change the watch missed"
 * status line settles the question on-device.  The start slog also moved
 * before the watch setup (proof the daemon got past daemon()).
 *
 * 1.4 rework ("Part B", scrobbler_spec.md §3 - the 1.3 loop woke every
 * second and hit the SD every 5 s even with nothing happening):
 *   - EVENT-DRIVEN: inotify watches the media DB and its parent dir; the
 *     main loop sleeps in poll() until a DB event, a deadline, or (fallback
 *     when inotify is unavailable) a 5 s/30 s poll tick.  No per-second
 *     wakeups, no per-second DB stats.
 *   - the scrobble rule is the fixed "a track played for 30 s is logged"
 *     (SCROBBLE_S): no half-length or four-minute cap heuristic, no <30 s
 *     length pre-rejection (short tracks simply never get there), no
 *     skip-line machinery - a track abandoned early produces no entry at
 *     all.
 *   - playback accounting is coarse: one 5 s sample (SAMPLE_MS) while a
 *     track is pending - the audio IRQ counter delta over the interval
 *     decides whether the whole interval counted.  The scrobble fires
 *     within +SAMPLE_MS of the threshold; pause/resume still accumulates
 *     only real playback time.
 *   - TIMELESS ONLY: every line is written with timestamp 0 and the
 *     #TZ/UNKNOWN header to <SD>/.scrobbler-timeless.log (queued through
 *     the pending file first).  The 1.3 clock subsystem (the
 *     set-RTC-at-boot scheme, the trusted-clock flag, the clock-only
 *     run mode) is removed - the stock player owns system time
 *     (system_if_set_system_time + hwclock -w --utc, kernel rtc hctosys
 *     at boot) and this daemon no longer touches the clock at all.
 *     Legacy 1.3 scrobbler.pending /
 *     .scrobbler.log queues are still delivered, unchanged.
 *   - durability: the internal log is write+flush (no fsync per entry);
 *     the SD log keeps fsync; the pending queue is fsynced only when an
 *     entry stays queued; the global sync() calls are gone.
 *   - housekeeping: a 5 s tick while anything is active (track pending or
 *     queued entries), 30 s while idle, checks the SD mount edge only
 *     (2 stats + access); the status log mirrors to the card at most
 *     every 300 s and only when it changed.
 *
 * The scrobbler is OFF by default (build 206): S93_scrobbled starts this
 * daemon only when /data/.dpsmod/scrobble is 1; the Playback Settings row
 * 15 toggles it live.
 *
 * Track length: not stored by the player; read best-effort from the file
 * header (FLAC, WAV, DSF, DFF, MP3 Xing/VBRI/CBR, M4A/ALAC mvhd) or, for
 * CUE tracks, from end_time - begin_time.  It only fills the log's length
 * column - it never gates the scrobble.
 *
 * usage: scrobbled [-d db] [-o sd-logfile] [-a alsa-status-glob] [-s sddir]
 *                  [-m statedir (/data/.dpsmod)] [-f] [-v]
 *   (host tests: the environment variable SCROBBLED_POLL forces the
 *    polling fallback, as if inotify init had failed)
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <glob.h>
#include <signal.h>
#include <limits.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include "minisql.h"
#include "tags.h"
/* 207: the version string comes from scrobbler_version.h -
 * GENERATED from dps-l2/mod/VERSION (the one source of version truth) by
 * gen_version.py; the emitted log line is byte-identical ("scrobbled 1.7
 * start"), so the host/qemu gates' waitfor literals are unchanged. */
#include "scrobbler_version.h"

static const char *db_path  = "/data/usrlocal_media.db";
static const char *log_path = NULL;              /* default: SD card, fallback /data */
static int verbose = 0;
static const char *alsa_glob = "/proc/asound/card*/pcm*p/sub*/status";

/* ------------------------------------------------------------- constants */
/* overridable on the host build (-DSCROBBLE_MS=... on the test command line);
 * the shipped values are fixed by the spec */
#ifndef SCROBBLE_MS
#define SCROBBLE_MS  30000ULL     /* the fixed scrobble rule: 30 s of playback */
#endif
#ifndef SAMPLE_MS
#define SAMPLE_MS    5000         /* playback accounting sample while pending */
#endif
#ifndef HOUSE_MS
#define HOUSE_MS     5000         /* housekeeping tick while active            */
#endif
#ifndef HOUSE_IDLE_MS
#define HOUSE_IDLE_MS 30000       /* housekeeping tick while idle              */
#endif
#ifndef BUSY_RETRY_MS
#define BUSY_RETRY_MS 300         /* DB busy (journal) retry backoff            */
#endif
#ifndef RETRY_MS
#define RETRY_MS     30000       /* pending-delivery retry while queued        */
#endif
#ifndef MIRROR_MS
#define MIRROR_MS    300000      /* status log mirror rate limit               */
#endif
#ifndef PROBE_MS
#define PROBE_MS     60000       /* wall-clock detection probe window          */
#endif
#ifndef STALL_MS
#define STALL_MS     15000       /* v1.6: pending-but-silent track -> stalled  */
#endif
/* v1.6: the next-sample gap.  min(SAMPLE_MS, remaining): while far from
 * the threshold the samples run at the coarse 5 s cadence; once within one
 * sample of the 30 s rule the next sample fires exactly at the crossing
 * (an absolute deadline - the 1.5 "wake early" arithmetic here was the
 * busy-spin). */
static uint64_t sample_gap(uint64_t played)
{
    uint64_t remaining = played >= SCROBBLE_MS ? 0 : SCROBBLE_MS - played;
    return remaining < (uint64_t)SAMPLE_MS ? remaining : (uint64_t)SAMPLE_MS;
}

/* ------------------------------------------------------------------ length */

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[3] << 24 | p[2] << 16 | p[1] << 8 | p[0]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p + 4) << 32 | le32(p); }

static int len_flac(FILE *f)
{
    uint8_t h[4 + 4 + 34];
    if (fread(h, 1, sizeof h, f) != sizeof h || memcmp(h, "fLaC", 4)) return -1;
    const uint8_t *si = h + 8;                       /* STREAMINFO is always first */
    uint32_t rate = (si[10] << 12) | (si[11] << 4) | (si[12] >> 4);
    uint64_t total = ((uint64_t)(si[13] & 0x0F) << 32) | be32(si + 14);
    return rate ? (int)(total / rate) : -1;
}

static int len_wav(FILE *f)
{
    uint8_t h[12], c[8];
    uint32_t byterate = 0;
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return -1;
    while (fread(c, 1, 8, f) == 8) {
        uint32_t sz = le32(c + 4);
        if (!memcmp(c, "fmt ", 4)) {
            uint8_t fm[16];
            if (sz < 16 || fread(fm, 1, 16, f) != 16) return -1;
            byterate = le32(fm + 8);
            fseek(f, sz - 16 + (sz & 1), SEEK_CUR);
        } else if (!memcmp(c, "data", 4)) {
            return byterate ? (int)(sz / byterate) : -1;
        } else fseek(f, sz + (sz & 1), SEEK_CUR);
    }
    return -1;
}

static int len_dsf(FILE *f)
{
    uint8_t h[28 + 52];
    if (fread(h, 1, sizeof h, f) != sizeof h || memcmp(h, "DSD ", 4) || memcmp(h + 28, "fmt ", 4)) return -1;
    uint32_t rate = le32(h + 28 + 28);
    uint64_t samples = le64(h + 28 + 36);
    return rate ? (int)(samples / rate) : -1;
}

static int len_dff(FILE *f)
{
    uint8_t h[16], c[12];
    uint32_t rate = 0, ch = 0;
    if (fread(h, 1, 16, f) != 16 || memcmp(h, "FRM8", 4) || memcmp(h + 12, "DSD ", 4)) return -1;
    while (fread(c, 1, 12, f) == 12) {
        uint64_t sz = be64(c + 4);
        if (!memcmp(c, "PROP", 4)) {                 /* descend: "SND " + sub-chunks */
            fseek(f, 4, SEEK_CUR);
            continue;
        }
        if (!memcmp(c, "FS  ", 4)) { uint8_t b[4]; if (fread(b, 1, 4, f) != 4) return -1; rate = be32(b); fseek(f, sz - 4, SEEK_CUR); continue; }
        if (!memcmp(c, "CHNL", 4)) { uint8_t b[2]; if (fread(b, 1, 2, f) != 2) return -1; ch = b[0] << 8 | b[1]; fseek(f, sz - 2, SEEK_CUR); continue; }
        if (!memcmp(c, "DSD ", 4)) return (rate && ch) ? (int)(sz * 8 / ch / rate) : -1;
        fseek(f, sz + (sz & 1), SEEK_CUR);
    }
    return -1;
}

static int len_mp3(FILE *f)
{
    static const int br_tab[2][16] = {
        {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0},   /* MPEG1 L3 */
        {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0} };     /* MPEG2/2.5 L3 */
    static const int sr_tab[4][3] = { {11025, 12000, 8000}, {0, 0, 0}, {22050, 24000, 16000}, {44100, 48000, 32000} };
    uint8_t b[10];
    long start = 0, fsize;
    fseek(f, 0, SEEK_END); fsize = ftell(f); fseek(f, 0, SEEK_SET);
    if (fread(b, 1, 10, f) != 10) return -1;
    if (!memcmp(b, "ID3", 3))
        start = 10 + ((b[6] & 0x7f) << 21 | (b[7] & 0x7f) << 14 | (b[8] & 0x7f) << 7 | (b[9] & 0x7f)) + ((b[5] & 0x10) ? 10 : 0);
    uint8_t buf[4096];
    fseek(f, start, SEEK_SET);
    size_t n = fread(buf, 1, sizeof buf, f);
    for (size_t i = 0; i + 4 < n; i++) {
        if (buf[i] != 0xFF || (buf[i + 1] & 0xE6) != 0xE2) continue;          /* sync + layer III */
        int ver = (buf[i + 1] >> 3) & 3, bri = buf[i + 2] >> 4, sri = (buf[i + 2] >> 2) & 3;
        if (ver == 1 || bri == 0 || bri == 15 || sri == 3) continue;
        int sr = sr_tab[ver][sri], br = br_tab[ver == 3 ? 0 : 1][bri] * 1000;
        int mono = (buf[i + 3] >> 6) == 3;
        int spf = ver == 3 ? 1152 : 576;
        int side = ver == 3 ? (mono ? 17 : 32) : (mono ? 9 : 17);
        const uint8_t *x = buf + i + 4 + side;
        if (x + 16 < buf + n && (!memcmp(x, "Xing", 4) || !memcmp(x, "Info", 4)) && (be32(x + 4) & 1))
            return (int)((uint64_t)be32(x + 8) * spf / sr);
        const uint8_t *v = buf + i + 4 + 32;
        if (v + 18 < buf + n && !memcmp(v, "VBRI", 4))
            return (int)((uint64_t)be32(v + 14) * spf / sr);
        return br ? (int)((uint64_t)(fsize - start - i) * 8 / br) : -1;       /* CBR estimate */
    }
    return -1;
}

/* walk MP4 boxes looking for moov/mvhd */
static int len_m4a_box(FILE *f, long end, int depth)
{
    uint8_t h[8];
    while (ftell(f) + 8 <= end && fread(h, 1, 8, f) == 8) {
        long pos = ftell(f) - 8;
        uint64_t sz = be32(h);
        if (sz == 1) { uint8_t l[8]; if (fread(l, 1, 8, f) != 8) return -1; sz = be64(l); }
        else if (sz == 0) sz = end - pos;
        if (sz < 8) return -1;
        if (!memcmp(h + 4, "moov", 4) && depth == 0) return len_m4a_box(f, pos + sz, 1);
        if (!memcmp(h + 4, "mvhd", 4)) {
            uint8_t m[32];
            if (fread(m, 1, 32, f) != 32) return -1;
            if (m[0] == 1) { uint32_t ts = be32(m + 20); return ts ? (int)(be64(m + 24) / ts) : -1; }
            uint32_t ts = be32(m + 12); return ts ? (int)(be32(m + 16) / ts) : -1;
        }
        fseek(f, pos + sz, SEEK_SET);
    }
    return -1;
}

static int track_length(const char *path, int begin, int end)
{
    if (end > begin && end - begin < 36000000) return (end - begin) / 1000;   /* CUE: ms */
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    const char *ext = strrchr(path, '.');
    int len = -1;
    if (ext) {
        ext++;
        if (!strcasecmp(ext, "flac")) len = len_flac(f);
        else if (!strcasecmp(ext, "wav")) len = len_wav(f);
        else if (!strcasecmp(ext, "dsf")) len = len_dsf(f);
        else if (!strcasecmp(ext, "dff")) len = len_dff(f);
        else if (!strcasecmp(ext, "mp3")) len = len_mp3(f);
        else if (!strcasecmp(ext, "opus") || !strcasecmp(ext, "ogg") || !strcasecmp(ext, "oga")) len = len_ogg(path);
        else if (!strcasecmp(ext, "m4a") || !strcasecmp(ext, "mp4") || !strcasecmp(ext, "aac") || !strcasecmp(ext, "alac")) {
            fseek(f, 0, SEEK_END); long e = ftell(f); fseek(f, 0, SEEK_SET);
            len = len_m4a_box(f, e, 0);
        }
    }
    fclose(f);
    return len;
}

/* -------------------------------------------------------- playback detection
 * 1. ALSA substream status files (state: RUNNING) - not present on the DPS-L2
 *    kernel (no /proc/asound/cardN/pcmNp), kept for other x30 builds.
 * 2. the audio DMA interrupt in /proc/interrupts: the I2S/AIC output is fed by
 *    the PDMA descriptor interrupt, which ticks ~10x/s only while samples are
 *    streamed and stops on pause/stop.  Whichever irq_names line starts
 *    counting first is used (see playing_now).
 * 3. neither found: count wall-clock time (pauses then count too).
 *
 * 1.4: called once per SAMPLE_MS interval (not per second); the probe window
 * is time-based (the caller passes probe_expired when the 60 s window ran
 * out - see the main loop). */

static void slog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static const char *irq_names[] = { "jz-asoc-aic", "pdma_desc", "pdma", NULL };
static const char *irq_file = "/proc/interrupts";
static int det_mode = -1;                  /* -1 probing, 0 alsa, 1 irq, 2 wall clock */
static char irq_name[32];
static unsigned long long irq_last;
static int irq_rate;                       /* last delta, for the status log */
static int probe_expired;                  /* set by the caller before playing_now() */

static int alsa_running(void)
{
    glob_t g;
    int run = 0;
    if (glob(alsa_glob, 0, NULL, &g)) return -1;      /* no status files at all */
    for (size_t i = 0; i < g.gl_pathc && !run; i++) {
        FILE *f = fopen(g.gl_pathv[i], "r");
        char line[128];
        if (!f) continue;
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "state:", 6) && strstr(line, "RUNNING")) { run = 1; break; }
        fclose(f);
    }
    globfree(&g);
    return run;
}

/* count of interrupt line `want` (exact action name at the end of the line); 1 if found */
static int irq_count(const char *want, unsigned long long *cnt)
{
    FILE *f = fopen(irq_file, "r");
    char line[256];
    int ok = 0;
    size_t wl = strlen(want);
    if (!f) return 0;
    while (!ok && fgets(line, sizeof line, f)) {
        char *c = strchr(line, ':'), *e = line + strlen(line);
        while (e > line && isspace((unsigned char)e[-1])) *--e = 0;
        if (!c || (size_t)(e - line) <= wl || strcmp(e - wl, want) || !isspace((unsigned char)e[-wl - 1]))
            continue;
        *cnt = strtoull(c + 1, NULL, 10);
        ok = 1;
    }
    fclose(f);
    return ok;
}

/* 1 = audio was played during the interval that just ended, 0 = not.
 * Probing: every irq_names line is sampled per call; the first one that
 * starts counting becomes the detector.  If none exists, or none moved
 * within 60 s of playback start (probe_expired), wall-clock time is
 * counted instead. */
static int playing_now(void)
{
    static unsigned long long base[8];
    static int have[8], probed;
    if (det_mode == 0) return alsa_running() > 0;
    if (det_mode == 1) {
        unsigned long long v;
        if (!irq_count(irq_name, &v)) return 0;
        irq_rate = (int)(v - irq_last);
        irq_last = v;
        return irq_rate > 0;
    }
    int a = alsa_running();
    if (a >= 0) { det_mode = 0; slog("playback detection: ALSA substream status"); return a; }
    int any = 0;
    for (int k = 0; irq_names[k] && k < 8; k++) {
        unsigned long long v;
        if (!irq_count(irq_names[k], &v)) { have[k] = 0; continue; }
        any = 1;
        if (have[k] && v > base[k]) {
            snprintf(irq_name, sizeof irq_name, "%s", irq_names[k]);
            irq_rate = (int)(v - base[k]); irq_last = v; det_mode = 1;
            slog("playback detection: audio DMA interrupt '%s' (no ALSA status files)", irq_name);
            return 1;
        }
        base[k] = v; have[k] = 1;
    }
    if (det_mode == 2) return 1;
    if (!probed) { probed = 1; slog("playback detection: waiting for an audio interrupt to start counting (%s)", any ? "candidates found" : "none listed"); }
    if (!any || probe_expired) {
        det_mode = 2;
        slog("playback detection: no audio interrupt moved - counting wall-clock time (pauses count too)");
        return 1;
    }
    return 0;
}

/* --------------------------------------------------------------- the log */

/* 207 §7.2/§7.4: the formatting-boundary sanitizer.  Every adopted
 * track's fields pass through here: tabs/newlines/CR become spaces (the
 * log format is tab-separated lines), runs of whitespace collapse to
 * one, leading/trailing space is trimmed, and invalid UTF-8 - stray
 * continuations, truncated sequences, overlongs, lone or CESU-8
 * surrogates, > U+10FFFF - becomes U+FFFD (one per maximal bad
 * subsequence), so a malformed tag can never corrupt the delivery
 * format.  The rewrite CANNOT be in place - U+FFFD expands (1 bad byte
 * -> 3), the write cursor would overtake the read cursor and re-process
 * its own output - so the sanitize runs into a bounded scratch and is
 * copied back without ever splitting a sequence; a field whose sanitized
 * form outgrows its buffer keeps the longest whole-sequence prefix. */
static void clean(char *s, size_t cap)
{
    static const uint32_t lo[] = { 0, 0, 0x80, 0x800, 0x10000 };
    /* the flat pass first: tabs/newlines never survive, whatever happens
     * below (also the whole behavior for a caller outside the scratch's
     * range - the production fields are exactly 512) */
    for (char *q = s; *q; q++)
        if (*q == '\t' || *q == '\n' || *q == '\r') *q = ' ';
    if (cap < 2 || cap > 512) return;
    /* U+FFFD EXPANDS (1 bad input byte -> 3 output bytes), so the sanitize
     * can NEVER run in place (the write cursor would overtake the read
     * cursor and re-process its own output - found the hard way).  Sanitize
     * into the scratch (worst case: 511 input bytes -> 1533 output + NUL),
     * then copy back WITHOUT ever splitting a sequence.  The daemon is
     * single-threaded; clean runs only on the adoption path. */
    static char tmp[512 * 3];
    const unsigned char *p = (const void *)s;
    char *w = tmp;
    const char *lim = tmp + sizeof tmp - 1;
    int sp = 0;                               /* a pending collapsed space */
    while (*p) {
        unsigned char c = *p;
        int n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 :
                (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        uint32_t cp;
        int ok = n > 0;
        if (ok) {
            cp = n == 1 ? c : c & (uint32_t)(0xFF >> (n + 1));
            for (int i = 1; i < n; i++) {
                if ((p[i] & 0xC0) != 0x80) { ok = 0; break; }
                cp = (cp << 6) | (p[i] & 0x3F);
            }
            if (ok && (cp < lo[n] || cp > 0x10FFFF ||
                       (cp >= 0xD800 && cp <= 0xDFFF)))
                ok = 0;                       /* overlong / out of range / surrogate */
        }
        int adv;                              /* how many input bytes this step consumed */
        if (ok) {
            adv = n;
        } else {
            /* one FFFD per maximal bad subsequence: the lead byte plus
             * whatever continuation bytes actually followed it (a
             * truncated sequence never eats the valid byte after it) */
            adv = 1;
            while ((p[adv] & 0xC0) == 0x80) adv++;
            cp = 0xFFFD;
        }
        if (cp == ' ') {
            sp = 1;                           /* collapse: emit at most one, later */
        } else {
            int on = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
            char seq[4];
            if (on == 1) {
                seq[0] = (char)cp;
            } else {
                static const unsigned hi[] = { 0, 0, 0xC0, 0xE0, 0xF0 };
                unsigned v2 = cp;
                for (int i = on - 1; i > 0; i--) { seq[i] = (char)(0x80 | (v2 & 0x3F)); v2 >>= 6; }
                seq[0] = (char)(hi[on] | v2);
            }
            if (w + (sp && w > tmp ? 1 : 0) + on > lim) break;
            if (sp && w > tmp) *w++ = ' ';    /* never a leading space */
            sp = 0;
            for (int i = 0; i < on; i++) *w++ = seq[i];
        }
        p += adv;
    }
    *w = 0;                                   /* a trailing pending space is dropped */
    /* the bounded copy-back: tmp holds only whole valid sequences, so the
     * cap cut never splits one - the field keeps the longest whole
     * sanitized prefix that fits */
    const unsigned char *q = (const void *)tmp;
    char *o = s, *e = s + cap - 1;
    while (*q) {
        int on = *q < 0x80 ? 1 : (*q & 0xE0) == 0xC0 ? 2 : (*q & 0xF0) == 0xE0 ? 3 : 4;
        if (o + on > e) break;
        for (int i = 0; i < on; i++) *o++ = (char)*q++;
    }
    *o = 0;
}

/*
 * Where scrobbles go.  The DPS-L2 has no user storage of its own: USB mass
 * storage exports only the SD card(s); /data is a small UBIFS partition on the
 * system NAND, reachable only over adb.  So:
 *   1. every scrobble is first appended to the player's internal memory:
 *        /data/.dpsmod/scrobbler.log           permanent copy (trimmed to ~512 KB)
 *        /data/.dpsmod/scrobbler-timeless.pending  not yet delivered to the SD
 *   2. the pending lines are appended to the SD card log as soon as a card is
 *      mounted (right away, or at the next housekeeping tick after inserting
 *      one), then the pending file is removed.  Nothing is lost when playing
 *      without a card, and deleting the SD log after uploading never brings
 *      old entries back.
 *
 * Timestamps: 1.4 writes TIMELESS lines only - timestamp 0, #TZ/UNKNOWN; the
 * uploader assigns the times (counting back from the upload, using the track
 * lengths).  Legacy 1.3 scrobbler.pending queues (.scrobbler.log, #TZ/UTC)
 * are still delivered by flush_pending() exactly as before - nothing is
 * rewritten or migrated.
 *
 * Status log: /data/.dpsmod/scrobbled.log (start, database, now playing,
 * every scrobble, SD delivery), mirrored to the SD card .dpsmod/ folder at
 * most every 300 s and only when it changed.
 */
#define HDR_TIMED    "#AUDIOSCROBBLER/1.1\n#TZ/UTC\n#CLIENT/DPS-L2 scrobbled 1.4\n"      /* 1.3 legacy queues only */      /* legacy queues only */
#define HDR_TIMELESS "#AUDIOSCROBBLER/1.1\n#TZ/UNKNOWN\n#CLIENT/DPS-L2 scrobbled 1.4\n"
static const char *state_dir = "/data/.dpsmod";              /* -m */
static char int_log[256];                                   /* state_dir/scrobbler.log */
static char pend_timed[256], pend_tless[256];               /* state_dir/scrobbler{,-timeless}.pending */
static char stat_log[256];                                  /* state_dir/scrobbled.log */
#define INT_LOG_MAX  (512 * 1024)
#define STAT_LOG_MAX (64 * 1024)
/* 207 §7.3: the pending queue's bound.  While no card is inserted the
 * queue is the only delivery record and would grow without limit; past
 * the bound the OLDEST half is dropped (drop-oldest policy, the newest
 * history is the valuable end) with one status line per trim.  256 KiB
 * is ~2-3 hundred scrobble lines (a line is <= ~2 KiB): several weeks
 * of card-less play, bounded flash use. */
#define PEND_MAX_BYTES (256 * 1024)
#define PEND_LINE_MAX  (8 * 1024)      /* a scrobble line is <= ~2 KiB; the reader window */
static const char *sd_dir   = "/mnt/sd_0";

/* status log: always written (not only with -v), one line per event */
__attribute__((format(printf, 1, 2))) static void slog(const char *fmt, ...);
static int status_dirty;                    /* set by every slog(): the mirror is due */
static void slog(const char *fmt, ...)
{
    struct stat st;
    if (stat(stat_log, &st) == 0 && st.st_size > STAT_LOG_MAX) {
        char old[sizeof stat_log + 4];
        snprintf(old, sizeof old, "%s.old", stat_log);
        rename(stat_log, old);
    }
    FILE *f = fopen(stat_log, "a");
    char ts[32];
    time_t now = time(NULL);
    struct timespec up;
    clock_gettime(CLOCK_MONOTONIC, &up);
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", gmtime(&now));
    va_list ap;
    if (f) {
        fprintf(f, "%s UTC up=%lds ", ts, (long)up.tv_sec);
        va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
        fputc('\n', f);
        fclose(f);
        status_dirty = 1;
    }
    if (verbose) { va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr); }
}

/* card really mounted (not just the empty mount-point dir on the rw rootfs) */
static int sd_mounted(void)
{
#ifdef SCROBBLED_TEST
    /* host/qemu tests: a marker file stands in for the SD mount so the
     * card-inserted / card-removed edges can be driven deterministically
     * (the production predicate needs a distinct st_dev mount point). */
    const char *mk = getenv("SCROBBLED_TEST_SD_FILE");
    if (mk && *mk) {
        struct stat st;
        return stat(mk, &st) == 0;
    }
#endif
    struct stat sd, mnt;
    char parent[256];
    snprintf(parent, sizeof parent, "%s/..", sd_dir);
    return stat(sd_dir, &sd) == 0 && S_ISDIR(sd.st_mode) && stat(parent, &mnt) == 0 &&
           sd.st_dev != mnt.st_dev && access(sd_dir, W_OK) == 0;
}

/* header: NULL = none, else written when the file is new/empty.
 * fsync_it: 0 = write+flush+close (internal log), 1 = +fsync (SD log, or
 * anything that must survive a power cut on its own).  1.4: no global sync()
 * anywhere - that flushed unrelated playback/SD data. */
static int append_lines(const char *path, const char *buf, size_t n, const char *header, int fsync_it)
{
    struct stat st;
    int fresh = stat(path, &st) != 0 || st.st_size == 0;
    FILE *f = fopen(path, "a");
    if (!f) { slog("cannot open %s: %s", path, strerror(errno)); return -1; }
    if (header && fresh) fputs(header, f);
    int ok = fwrite(buf, 1, n, f) == n;
    ok &= fflush(f) == 0;
    if (ok && fsync_it) ok &= fsync(fileno(f)) == 0;
    ok &= fclose(f) == 0;
    return ok ? 0 : -1;
}

/* fsync an already-closed file by path (the pending queue that stays
 * queued after a failed SD delivery) */
static void fsync_file(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd >= 0) { fsync(fd); close(fd); }
}

static char *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 4096, len = 0, r;
    char *b = malloc(cap + 1);
    while (b && (r = fread(b + len, 1, cap - len, f)) > 0) {
        len += r;
        if (len == cap) { char *nb = realloc(b, cap * 2 + 1); if (!nb) { free(b); b = NULL; break; } b = nb; cap *= 2; }
    }
    fclose(f);
    if (b) { b[len] = 0; *n = len; }
    return b;
}

/* keep the newest half when the internal copy grows past INT_LOG_MAX */
static void trim_int_log(void)
{
    struct stat st;
    if (stat(int_log, &st) || st.st_size <= INT_LOG_MAX) return;
    size_t n; char *b = slurp(int_log, &n);
    if (!b) return;
    char *p = strchr(b + n / 2, '\n');
    char tmp[sizeof int_log + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", int_log);
    unlink(tmp);
    if (p && append_lines(tmp, p + 1, n - (p + 1 - b), HDR_TIMELESS, 0) == 0) rename(tmp, int_log);
    free(b);
}

/* ------------------------- 207 §7.3: the pending queue's hard edges -----
 * The queue stays a plain-text line queue (no new format); these fix its
 * failure modes directly: a power loss mid-append leaves a TORN TRAILING
 * line (discarded once at startup - an undeliverable half-line is garbage,
 * and delivery must never see it), an unbounded card-less growth (the
 * drop-oldest bound below), and the whole-file slurp on delivery (streamed
 * line-by-line now, never a full-queue allocation; on a write failure the
 * UNdelivered tail is kept via temp+rename, so a retry resumes at the
 * exact line instead of re-delivering the whole file). */

/* truncate a torn trailing line (no final '\n'); whole-line files are
 * left untouched.  Called once at startup for both queues, before any
 * delivery. */
static void pend_trim_torn(const char *pend)
{
    FILE *f = fopen(pend, "r+b");
    if (!f) return;
    if (fseek(f, 0, SEEK_END)) { fclose(f); return; }
    long size = ftell(f);
    if (size <= 0) { fclose(f); return; }    /* empty: nothing can be torn */
    if (fseek(f, size - 1, SEEK_SET) != 0) { fclose(f); return; }
    if (fgetc(f) == '\n') { fclose(f); return; }   /* whole lines */
    long pos = size - 1;
    char buf[4096];
    while (pos > 0) {                       /* walk back in bounded chunks */
        long chunk = pos > (long)sizeof buf ? (long)sizeof buf : pos;
        long base = pos - chunk;
        if (fseek(f, base, SEEK_SET)) break;
        if (fread(buf, 1, chunk, f) != (size_t)chunk) break;
        long keep = -1;
        for (long i = chunk - 1; i >= 0; i--)
            if (buf[i] == '\n') { keep = base + i + 1; break; }
        if (keep >= 0) {
            if (ftruncate(fileno(f), keep) == 0)
                slog("pending: discarded a %ld-byte torn trailing line in %s (power loss mid-append)",
                     size - keep, pend);
            fclose(f);
            return;
        }
        pos = base;
    }
    /* no newline at all: the whole file is one torn line */
    if (ftruncate(fileno(f), 0) == 0)
        slog("pending: discarded the %ld-byte torn %s (no complete line)", size, pend);
    fclose(f);
}

/* replace pend with pend[off..end), streamed through a temp + rename
 * (atomic: a crash leaves either the old or the new file, never a
 * half-written one).  0 = ok. */
static int pend_rewrite_tail(const char *pend, long off)
{
    char tmp[300];
    if (off < 0) off = 0;
    if (snprintf(tmp, sizeof tmp, "%s.tmp", pend) >= (int)sizeof tmp) return -1;
    FILE *in = fopen(pend, "rb");
    if (!in) return -1;
    if (fseek(in, off, SEEK_SET) != 0) { fclose(in); return -1; }
    unlink(tmp);                             /* a stale tmp from a crashed rewrite; ENOENT is fine */
    FILE *out = fopen(tmp, "wb");
    if (!out) { fclose(in); return -1; }
    char buf[4096];
    size_t r;
    int ok = 1;
    while (ok && (r = fread(buf, 1, sizeof buf, in)) > 0)
        ok = fwrite(buf, 1, r, out) == r;
    ok &= fflush(out) == 0;
    ok &= fclose(out) == 0;
    fclose(in);
    if (!ok) { unlink(tmp); slog("pending: cannot rewrite %s tail (%s) - the queue is left as-is", pend, strerror(errno)); return -1; }
    if (rename(tmp, pend) != 0) {
        slog("pending: cannot finalize %s (%s) - the queue is left as-is", pend, strerror(errno));
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* the bound: past PEND_MAX_BYTES drop the oldest half (whole lines only,
 * the first line boundary at/after the midpoint; the forward search is
 * bounded by PEND_LINE_MAX - a queue whose newest half contains no line
 * boundary at all is logged and left alone, never cut mid-line). */
static void pend_bound(const char *pend)
{
    struct stat st;
    if (stat(pend, &st) || st.st_size <= PEND_MAX_BYTES) return;
    long half = st.st_size / 2;
    FILE *f = fopen(pend, "rb");
    if (!f) return;
    if (fseek(f, half, SEEK_SET) != 0) { fclose(f); return; }
    long nl = -1, searched = 0;
    int c;
    while (searched < PEND_LINE_MAX && (c = getc(f)) != EOF) {
        searched++;
        if (c == '\n') { nl = half + searched; break; }
    }
    fclose(f);
    if (nl < 0) {
        slog("pending: %s is %ld bytes with no line boundary in its newest half - not trimmed",
             pend, (long)st.st_size);
        return;
    }
    if (pend_rewrite_tail(pend, nl) == 0)
        slog("pending: %s exceeded the %d-byte bound (%ld) - dropped the oldest %ld bytes (drop-oldest, 207 §7.3)",
             pend, PEND_MAX_BYTES, (long)st.st_size, nl);
}

/* one pending queue -> its SD card log; 1 = delivered, 0 = nothing / no card, -1 = error.
 * 207 §7.3: streamed line-by-line (never a full-queue allocation).  The
 * confirmed prefix (the bytes of fully written lines) is delivered and
 * fsynced; on a write failure the undelivered tail is kept via
 * temp+rename, so the RETRY_MS retry resumes at the exact line instead
 * of appending the whole file again (at-least-once on power loss still
 * holds: a crash between the SD fsync and the tail rewrite re-delivers
 * the confirmed prefix). */
static int flush_one(const char *pend, const char *name, const char *header)
{
    struct stat st;
    if (stat(pend, &st) || st.st_size == 0) return 0;
    char sdlog[256];
    if (log_path) snprintf(sdlog, sizeof sdlog, "%s%s", log_path, strcmp(name, ".scrobbler.log") ? ".timeless" : "");
    else if (sd_mounted()) snprintf(sdlog, sizeof sdlog, "%s/%s", sd_dir, name);
    else return 0;
    FILE *in = fopen(pend, "rb");
    if (!in) return -1;
    struct stat sst;
    int have_sst = stat(sdlog, &sst) == 0;
    long start_size = have_sst ? (long)sst.st_size : 0;   /* 0 covers the created-empty case too */
    int fresh = !have_sst || sst.st_size == 0;
    FILE *out = fopen(sdlog, "a");
    if (!out) { slog("cannot open %s: %s", sdlog, strerror(errno)); fclose(in); return -1; }
    char line[PEND_LINE_MAX];
    size_t llen = 0, delivered = 0;
    size_t chunk_conf = 0;                   /* 207: oversized-chunk bytes of the CURRENT line */
    long durable = 0;                        /* pend bytes that reached the card durably */
    int fail = 0;
    if (fresh && header) {
        size_t hn = strlen(header);
        if (fwrite(header, 1, hn, out) != hn) fail = 1;
    }
    while (!fail) {
        int c = getc(in);
        if (c == EOF) break;
        if (llen + 1 >= sizeof line) {       /* an oversized line: passed through
                                              * unconfirmed (a scrobble line is <= ~2 KiB;
                                              * legacy garbage, best effort) */
            if (fwrite(line, 1, llen, out) != llen) { fail = 1; break; }
            delivered += llen;               /* 207: every byte
                                              * written to the card counts as delivered */
            chunk_conf += llen;              /* ...and toward the line's durable offset -
                                              * the old code never counted oversized
                                              * chunks, so st_size never matched durable
                                              * and the tail rewrite ran at the WRONG
                                              * offset (before the oversized line,
                                              * re-delivering it) */
            llen = 0;
        }
        line[llen++] = (char)c;
        if (c == '\n') {
            if (fwrite(line, 1, llen, out) != llen) { fail = 1; break; }
            durable += (long)(chunk_conf + llen);     /* candidate - confirmed by the flush below */
            chunk_conf = 0;
            delivered += llen;
            llen = 0;
        }
    }
    /* the flush decides durability: a successful fwrite is NOT enough.
     * On any failure the card side is rolled back to the last whole-line
     * position (a torn partial line must never ride into the delivery
     * log) and nothing is claimed durable - the queue is re-delivered
     * whole (at-least-once, the documented power-loss semantics). */
    int ok = !fail && fflush(out) == 0;
    if (ok) ok = fsync(fileno(out)) == 0;
    if (!ok) {
        size_t hdr = (fresh && header && !fail) ? strlen(header) : 0;
        long keep = start_size + (long)hdr + durable;   /* the last whole-line position */
        fflush(out);                         /* best effort, then roll back: */
        if (ftruncate(fileno(out), keep) != 0)
            slog("delivery failed AND %s could not be rolled back - a torn partial line may sit at its end", sdlog);
        durable = 0;
    }
    int crc = fclose(out);
    fclose(in);
    if (!ok || crc != 0) return -1;          /* the queue is untouched */
    if ((long)st.st_size == durable) {
        if (unlink(pend) != 0)
            slog("delivered %zu bytes -> %s but cannot remove it (%s) - it will re-deliver (at-least-once)",
                 delivered, sdlog, strerror(errno));
        else
            slog("delivered %zu bytes -> %s", delivered, sdlog);
        return 1;
    }
    if (delivered) {                         /* a torn trailing line was never delivered.
                                              * 207: it is
                                              * discarded NOW, not at the next boot -
                                              * the old code kept it queued, where a
                                              * later append could concatenate onto
                                              * the torn bytes (a corrupt line).  The
                                              * startup trim's own rule applied inline:
                                              * an undeliverable half-line is garbage. */
        if (unlink(pend) != 0) {
            slog("delivered %zu bytes -> %s but cannot remove %s (%s) - the torn tail stays until the startup trim",
                 delivered, sdlog, pend, strerror(errno));
            return -1;
        }
        slog("delivered %zu bytes -> %s (a %ld-byte torn trailing line discarded - it was never a complete entry)",
             delivered, sdlog, (long)st.st_size - durable);
        return 1;
    }
    return 0;                                /* nothing deliverable (a single torn line) */
}

static int flush_pending(void)
{
    int a = flush_one(pend_timed, ".scrobbler.log", HDR_TIMED);        /* legacy 1.3 queues */
    int b = flush_one(pend_tless, ".scrobbler-timeless.log", HDR_TIMELESS);
    return a < 0 || b < 0 ? -1 : a > 0 || b > 0;
}

/* status log -> <SD>/.dpsmod/scrobbled.log; called only when dirty, mounted
 * and MIRROR_MS has passed (or on the card's rising edge) */
static void mirror_status(void)
{
    char dir[256], dst[300];
    snprintf(dir, sizeof dir, "%s/.dpsmod", sd_dir);
    mkdir(dir, 0755);
    snprintf(dst, sizeof dst, "%s/scrobbled.log", dir);
    size_t n; char *b = slurp(stat_log, &n);
    if (!b) return;
    FILE *f = fopen(dst, "w");
    if (f) {
        fwrite(b, 1, n, f);
        fclose(f);
        status_dirty = 0;
    }
    free(b);
}

/* every new scrobble is timeless (scrobbler_spec.md §3.3): timestamp 0,
 * #TZ/UNKNOWN, queued for <SD>/.scrobbler-timeless.log.  No rating/S lines. */
static int pending_dirty;                   /* an entry is queued, not yet delivered */
static uint64_t t_retry;                    /* pending-delivery retry deadline (0 = none) */
static uint64_t mono_ms(void);
static void write_entry(const char *artist, const char *album, const char *title, int trk, int len)
{
    char line[2048], tn[12] = "";
    if (trk > 0) snprintf(tn, sizeof tn, "%d", trk);
    /* artist album title tracknum length rating timestamp mbid */
    int n = snprintf(line, sizeof line, "%s\t%s\t%s\t%s\t%d\tL\t0\t\n", artist, album, title, tn, len);
    if (n < 0 || n >= (int)sizeof line) { slog("entry too long - skipped: %s - %s", artist, title); return; }
    mkdir(state_dir, 0755);
    if (append_lines(int_log, line, n, HDR_TIMELESS, 0))
        slog("cannot mirror the scrobble in %s (the queue copy stands)", int_log);
    if (append_lines(pend_tless, line, n, NULL, 0)) slog("cannot queue scrobble in %s", pend_tless);
    else pend_bound(pend_tless);               /* 207 §7.3: the drop-oldest bound */
    trim_int_log();
    int d = flush_pending();
    if (d == 1) pending_dirty = 0;
    else {
        pending_dirty = 1;                    /* stays queued: make it durable now */
        fsync_file(pend_tless);
        /* a write failure while the card is mounted is usually transient (EAGAIN,
         * a full card mid-housekeeping): schedule the same RETRY_MS retry the
         * card-insertion path uses, so delivery does not wait for the next
         * scrobble or a card cycle.  d == 0 (no card) deliberately arms
         * nothing - delivery there stays edge-driven (insertion). */
        if (d < 0) t_retry = mono_ms() + RETRY_MS;
    }
    slog("SCROBBLED %s - %s [%s] len=%ds (timeless, ts=0) -> %s%s",
         artist, title, album, len,
         ".scrobbler-timeless.log",
         d == 1 ? " (on SD card)" : d < 0 ? " (SD write failed, kept in queue)" : " (queued, no SD card)");
}

/* ------------------------------------------------------------- the DB watch */

static int ifd = -1, wd_db = -1, wd_dir = -1;   /* inotify; ifd < 0 = polling fallback */
static uint64_t wdog_ms = 0;                    /* v1.5: 0 = auto (active/idle housekeeping cadence) */
static int wdog_only = 0;                       /* v1.5: host-test mode - inotify armed but never read */
static char db_dir[256], db_base[64];            /* parent dir + basename of db_path */

static void inotify_arm(void)
{
    wd_db = inotify_add_watch(ifd, db_path, IN_MODIFY | IN_CLOSE_WRITE | IN_ATTRIB);
    wd_dir = inotify_add_watch(ifd, db_dir, IN_CREATE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE);
    if (wd_db < 0 && wd_dir < 0)
        /* 207 §7.2: do not CLAIM inotify when nothing could be watched -
         * the watchdog poll is then the only detector (log the truth) */
        slog("db watch: NO watch could be armed (%s) - the watchdog poll is the only detector",
             strerror(errno));
    else if (wd_db < 0)                          /* DB not there (yet): the parent watch sees it appear */
        slog("db watch: cannot watch %s (%s) - watching the directory only", db_path, strerror(errno));
}

/* drain pending inotify events; returns 1 when a DB-related event arrived */
static int inotify_drain(void)
{
    char buf[4096] __attribute__((aligned(8)));
    int db_evt = 0, rearm = 0, db_appeared = 0;
    while (1) {
        ssize_t n = read(ifd, buf, sizeof buf);
        if (n <= 0) break;
        for (char *p = buf; p < buf + n; ) {
            struct inotify_event *e = (void *)p;
            if (e->wd == wd_db) db_evt = 1;
            else if (e->wd == wd_dir && e->len && !strncmp(e->name, db_base, strlen(db_base)))
                db_evt = 1;                     /* the DB itself, or its -journal */
            /* 207 §7.2: the DB was created/moved IN while its own watch was
             * down (missing at boot, or deleted+recreated): grab the watch
             * NOW, or the daemon stays deaf to its writes - dir-level
             * events fire only on create/move/delete, never on plain
             * writes, so without this re-arm only the watchdog would
             * notice subsequent tracks */
            if (e->wd == wd_dir && e->len && !strcmp(e->name, db_base) &&
                (e->mask & (IN_CREATE | IN_MOVED_TO)) && wd_db < 0)
                db_appeared = 1;
            if (e->mask & IN_IGNORED) {         /* the watched file was deleted/moved */
                if (e->wd == wd_db) wd_db = -1;
                if (e->wd == wd_dir) wd_dir = -1;
                rearm = 1;
            }
            p += sizeof *e + e->len;
        }
    }
    if (rearm || db_appeared) { inotify_arm(); db_evt = 1; }   /* (re)arm: look again */
    return db_evt;
}

/* ------------------------------------------------------------------- main */

struct track {
    int64_t rowid;
    char path[1024], title[512], album[512], artist[512];
    char dbpath[1024];          /* as stored by the player: "a:\dir\file.flac" */
    const char *source;         /* where artist/title came from */
    int length, trk;
    uint64_t played_ms;         /* counted playback time (samples) */
    uint64_t last_sample_ms;    /* when the last playback sample ran */
    int done;
};

/* HISTORY_TABLE columns: 0 id, 1 path, 2 name, 3 album, 4 artist, 5 genre, 6 year,
 * 7 ck_id, 8 has_child_file, 9 begin_time, 10 end_time, 11 cue_id, ...
 * returns 1 = new data in *t, 0 = DB unchanged, -1 = busy/error */
static uint32_t change_counter;
static int newest(struct track *t)
{
    struct ms_row r;
    int rc = ms_newest_row(db_path, "HISTORY_TABLE", &change_counter, &r);
    if (rc != 1) return rc;
    if (r.ncol < 11) { ms_free_row(&r); return -1; }
    memset(t, 0, sizeof *t);
    t->rowid = r.rowid;
#define COPY(dst, col) snprintf(dst, sizeof dst, "%s", r.text[col] ? r.text[col] : "")
    COPY(t->dbpath, 1); COPY(t->title, 2); COPY(t->album, 3); COPY(t->artist, 4);
#undef COPY
    int begin = (int)r.ival[9], end = (int)r.ival[10];
    ms_free_row(&r);
    map_path(t->dbpath, t->path, sizeof t->path);
    t->source = "player database";
    t->length = -1;
    /* 207 §7.2: read the file's tags whenever artist OR title is missing
     * (and for the track number, which HISTORY_TABLE does not carry),
     * then merge ONLY the missing fields - a valid DB value is never
     * overwritten, and an EMPTY tag field never replaces anything.
     * Folder playback (artist empty) stays the special case: the DB's
     * title column holds the FILE NAME there, so a real tag title
     * always beats it; with no title tag the filename is kept (it is
     * the DB's own metadata, better than an empty scrobble field). */
    int folder = !t->artist[0];
    if (folder || !t->title[0] || !t->trk) {
        static struct tags tg;
        read_tags(t->path, &tg);
#define FILL(dst, src) do { if (!(dst)[0] && (src)[0]) snprintf(dst, sizeof dst, "%s", src); } while (0)
        FILL(t->artist, tg.artist);
        if (folder && tg.title[0])
            snprintf(t->title, sizeof t->title, "%s", tg.title);   /* beats the filename */
        else
            FILL(t->title, tg.title);
        FILL(t->album, tg.album);
#undef FILL
        if (!t->trk && tg.track > 0) t->trk = tg.track;
        if (folder) {
            if (tg.length > 0) t->length = tg.length;
            t->source = tg.source ? tg.source : "no tags";
        }
    }
    if (t->length < 0 || end > begin) t->length = track_length(t->path, begin, end);
    return 1;
}

static volatile sig_atomic_t stop;
static void on_sig(int s) { (void)s; stop = 1; }

/* --------------------------------------------------- 207 §7.5: the lock
 * Single-instance enforcement WITHOUT flock (the shipped busybox has
 * none): a mkdir-ATOMIC lock directory under the state dir.  mkdir(2)
 * succeeds for exactly one concurrent caller; a crashed or SIGKILLed
 * daemon leaves the directory behind with a DEAD pid inside, which the
 * next start detects (pid gone, or reused by a non-scrobbled process)
 * and cleans.  Ownership is remembered so the loser of the race - and
 * the arg-parse failure paths, which never reach here - can never
 * remove a lock they do not hold.  S93 start/stop coordinate through
 * the pid file: stop TERMs and waits bounded; start TERMs a live
 * leftover (the UI toggle's killall may still be mid-exit) and waits
 * the same bound. */
static char lock_dir[1024], lock_pidf[1104];
static int  lock_owned;

static int pid_is_scrobbled(int pid)
{
    /* Compare against OUR OWN /proc/<pid>/comm, not the literal
     * "scrobbled": comm carries the executable's NAME (device:
     * /usr/bin/scrobbled), so a literal compare would mis-fire for any
     * differently-named copy of this same daemon (host tests, an
     * alternate install path) - a second instance then mistook a LIVE
     * lock for a stale one and took it over.  Self-comparison is
     * rename-safe and still separates genuine pid reuse (an unrelated
     * process has a different comm). */
    static char mine[32];
    if (!mine[0]) {
        int fd = open("/proc/self/comm", O_RDONLY);
        if (fd >= 0) {
            ssize_t n = read(fd, mine, sizeof mine - 1);
            close(fd);
            if (n <= 0) mine[0] = 0;
            else { mine[n] = 0; char *nl = strchr(mine, '\n'); if (nl) *nl = 0; }
        }
        if (!mine[0]) snprintf(mine, sizeof mine, "scrobbled");   /* no /proc: assume the shipped name */
    }
    char p[64], comm[32];
    snprintf(p, sizeof p, "/proc/%d/comm", pid);
    int fd = open(p, O_RDONLY);
    if (fd < 0) return 0;                    /* gone (or no /proc) */
    ssize_t n = read(fd, comm, sizeof comm - 1);
    close(fd);
    if (n <= 0) return 0;
    comm[n] = 0;
    char *nl = strchr(comm, '\n');
    if (nl) *nl = 0;
    return !strcmp(comm, mine);
}

static void lock_release(void)
{
    if (!lock_owned) return;
    unlink(lock_pidf);
    rmdir(lock_dir);
    lock_owned = 0;
}

/* 0 = took it, 1 = a live instance holds it, -1 = error */
static int lock_take(void)
{
    if (mkdir(lock_dir, 0755) == 0) goto mine;
    if (errno != EEXIST) return -1;
    {
        /* someone's lock: a dead (or reused) pid inside makes it stale -
         * clean and retry ONCE; a live scrobbled owns it */
        char buf[32];
        int fd = open(lock_pidf, O_RDONLY);
        int old = 0;
        if (fd >= 0) {
            ssize_t n = read(fd, buf, sizeof buf - 1);
            close(fd);
            if (n > 0) { buf[n] = 0; old = atoi(buf); }
        }
        if (old > 0 && pid_is_scrobbled(old)) return 1;
        slog("scrobbler lock stale (pid %d not running) - removing", old);
        if (unlink(lock_pidf) && errno != ENOENT) return -1;
        if (rmdir(lock_dir) && errno != ENOENT) return -1;
        if (mkdir(lock_dir, 0755) != 0) return -1;
    }
mine:
    {
        char buf[32];
        int n = snprintf(buf, sizeof buf, "%d\n", (int)getpid());
        int fd = open(lock_pidf, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) { rmdir(lock_dir); return -1; }
        if (write(fd, buf, n) < 0) { close(fd); unlink(lock_pidf); rmdir(lock_dir); return -1; }
        close(fd);
    }
    lock_owned = 1;
    return 0;
}


static uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

int main(int argc, char **argv)
{
    int fg = 0, c;
    while ((c = getopt(argc, argv, "d:o:a:i:s:m:fv")) != -1) switch (c) {
        case 'd': db_path = optarg; break;
        case 'o': log_path = optarg; break;
        case 'a': alsa_glob = optarg; break;
        case 'i': irq_file = optarg; break;
        case 's': sd_dir = optarg; break;
        case 'm': state_dir = optarg; break;
        case 'f': fg = 1; break;
        case 'v': verbose = 1; fg = 1; break;
        default: fprintf(stderr, "usage: %s [-d db] [-o log] [-a alsa-glob] [-i irqfile] [-s sddir] [-m statedir] [-f] [-v]\n", argv[0]); return 2;
    }
    snprintf(int_log, sizeof int_log, "%s/scrobbler.log", state_dir);
    snprintf(pend_timed, sizeof pend_timed, "%s/scrobbler.pending", state_dir);
    snprintf(pend_tless, sizeof pend_tless, "%s/scrobbler-timeless.pending", state_dir);
    snprintf(stat_log, sizeof stat_log, "%s/scrobbled.log", state_dir);
    /* the DB's parent dir + basename (for the inotify filters) */
    {
        const char *sl = strrchr(db_path, '/');
        snprintf(db_base, sizeof db_base, "%s", sl ? sl + 1 : db_path);
        size_t dl = sl ? (size_t)(sl - db_path) : 1;
        if (dl >= sizeof db_dir) dl = sizeof db_dir - 1;
        memcpy(db_dir, db_path, dl); db_dir[dl] = 0;
        if (!db_dir[0]) snprintf(db_dir, sizeof db_dir, "%s", "/");
    }
    if (!fg && daemon(0, 0)) return 1;
    /* 207 §7.5: bounded shutdown, made EXPLICIT.  The old signal()
     * installs with SA_RESTART, and the first draft of this change
     * assumed a mid-poll SIGTERM would then linger out the whole idle
     * timeout - WRONG, measured against HEAD: exit in 0.02 s, because
     * signal(7) lists poll(2) among the calls NEVER restarted, even
     * with SA_RESTART.  Installing via sigaction with sa_flags=0 keeps
     * the prompt-exit property from depending on that exception table
     * (the loop's stop check right after poll is the actual mechanism);
     * scenario O pins the bound either way. */
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on_sig;
        sigaction(SIGTERM, &sa, NULL);
        sigaction(SIGINT, &sa, NULL);
    }
    mkdir(state_dir, 0755);
    /* 207 §7.5: the single-instance lock (after daemonize: both children
     * of a racing double-start compete for the mkdir, the loser exits
     * here - BEFORE the start line, so the log never claims a second
     * start).  "Another instance" is SUCCESS for the caller (the
     * desired state, a running scrobbled, is already satisfied). */
    snprintf(lock_dir, sizeof lock_dir, "%s/scrobbler.lock", state_dir);
    snprintf(lock_pidf, sizeof lock_pidf, "%s/pid", lock_dir);
    {
        int l = lock_take();
        if (l == 1) {
            char buf[32];
            int fd = open(lock_pidf, O_RDONLY), old = 0;
            if (fd >= 0) {
                ssize_t n = read(fd, buf, sizeof buf - 1);
                close(fd);
                if (n > 0) { buf[n] = 0; old = atoi(buf); }
            }
            slog("another scrobbled instance (pid %d) is running - exiting", old);
            return 0;
        }
        if (l < 0) { slog("scrobbler lock: cannot take %s (%s) - exiting", lock_dir, strerror(errno)); return 1; }
    }

    int sd_present = sd_mounted();
    /* v1.5: the start line goes BEFORE the watch setup - round 5 (§29.9)
     * needed proof the daemon got past daemon(), and the first slog is
     * that proof even if everything after it dies. */
    slog("scrobbled " SCROBBLER_VERSION " start: db %s, SD %s (%s), timestamps: timeless (0)",
         db_path, sd_dir, sd_present ? "mounted" : "no card yet");

    /* the DB watch: inotify, or the polling fallback (host tests can force it
     * with SCROBBLED_POLL in the environment) */
    if (!getenv("SCROBBLED_POLL")) {
        ifd = inotify_init1(IN_CLOEXEC);
        if (ifd < 0 && (errno == ENOSYS || errno == EINVAL))
            ifd = inotify_init();                       /* very old libc/kernel fallback */
        if (ifd >= 0) {
            /* non-blocking: the drain loop must return to the scheduler once
             * the current event batch is consumed (a blocking second read
             * would hang the daemon until the next DB write) */
            fcntl(ifd, F_SETFL, O_NONBLOCK);
            inotify_arm();
        }
    }
    if (ifd >= 0) {
        /* v1.5: the watchdog - poll newest() at the housekeeping cadence
         * even with inotify armed (report §29.9, round 5: the daemon ran
         * but never noticed tracks on the device; whether the device
         * filesystem's inotify delivery is dead or the daemon was dying,
         * this bounds a dead watch's detection lag at one tick, and the
         * "watchdog caught" line below is the on-device diagnostic either
         * way).  Idempotent by rowid comparison - the same adoption block
         * handles watchdog hits and inotify events. */
        if (getenv("SCROBBLED_WDOG_MS"))
            wdog_ms = strtoul(getenv("SCROBBLED_WDOG_MS"), NULL, 0);
        if (getenv("SCROBBLED_WATCHDOG_ONLY"))        /* host test: arm inotify but never read it */
            wdog_only = 1;
        /* 207 §7.2: say the truth about what is armed - inotify (possibly
         * DB- or dir-only, inotify_arm logged which) or, when both watches
         * failed, an explicit polling-fallback claim */
        slog("db watch: %s + watchdog poll every %llu ms%s",
             (wd_db < 0 && wd_dir < 0) ? "NO inotify watch armed (polling fallback)" :
             (wd_db < 0) ? "inotify (directory only)" : "inotify",
             (unsigned long long)(wdog_ms ? wdog_ms : HOUSE_IDLE_MS),
             wdog_only ? " (watchdog-only test mode)" : "");
    } else {
        slog("db watch: polling fallback (inotify unavailable; 5 s active / 30 s idle)");
    }
    /* 207 §7.3: a power loss mid-append leaves a torn trailing line -
     * discard it before any delivery (an undeliverable half-line would
     * otherwise ride into the SD log forever) */
    pend_trim_torn(pend_tless);
    pend_trim_torn(pend_timed);
    if (sd_present) flush_pending();                     /* deliver legacy queues at boot */

    struct track cur = {0}, nt;
    int have = 0, baseline = 0, last_rc = 99, last_run = -1;

    /* the baseline: ignore whatever was newest when the daemon started */
    while (!stop && !baseline) {
        int rc = newest(&cur);
        if (rc != last_rc) {
            if (rc == 1) slog("database ok, newest history row %lld (not scrobbled: was there at start)", (long long)cur.rowid);
            else if (rc == 0) slog("database ok, history empty");
            else slog("database not readable yet (rc %d), retrying", rc);
            last_rc = rc;
        }
        if (rc == 1) { cur.done = 1; have = 1; baseline = 1; }
        else if (rc == 0) baseline = 1;
        else usleep(500 * 1000);
    }

    uint64_t now = mono_ms();
    uint64_t t_sample = now;         /* next playback sample */
    int      stalled = 0;            /* v1.6: pending track went silent - not sampled until it resumes */
    uint64_t last_progress = now;    /* v1.6: last sample that counted playback */
    uint64_t t_house  = now;         /* next housekeeping tick */
    uint64_t t_dbpoll = now;         /* fallback mode only: next DB poll tick */
    uint64_t t_wdog   = now;        /* v1.5: next watchdog DB poll tick (inotify mode) */
    uint64_t t_busy   = 0;           /* DB busy retry deadline (0 = none) */
    uint64_t t_mirror = 0;           /* status mirror deadline (0 = not scheduled) */
    uint64_t probe_until = 0;        /* wall-clock-detection probe window */

    while (!stop) {
        now = mono_ms();

        /* ---- the poll timeout: the earliest deadline */
        int timeout = HOUSE_IDLE_MS;
        int active = (have && !cur.done && !stalled) || pending_dirty;
        /* v1.7: a STALLED track no longer holds
         * the 5 s active housekeeping cadence - it rides the 30 s idle
         * tick (the resume check runs on every tick either way; the
         * counting restarts at the resume moment, so the lag costs
         * nothing but detection latency).  status_dirty does not drive
         * the tick rate either: with no card it can never be cleared,
         * and the mirror has its own deadline. */
        if (now >= t_house) timeout = 0;
        else {
            timeout = (int)(t_house - now);
            if (timeout > (active ? HOUSE_MS : HOUSE_IDLE_MS)) timeout = active ? HOUSE_MS : HOUSE_IDLE_MS;
        }
        if (have && !cur.done && !stalled) {
            /* v1.6: a plain absolute deadline.  The 1.5 "wake early for the
             * threshold" condition (now + want >= t_sample, want =
             * min(remaining, SAMPLE_MS)) was a tautology whenever
             * remaining >= SAMPLE_MS - poll(…, 0) in a tight loop, ~100% CPU
             * for the whole pending period, indefinitely after a pause
             * (the reproduced critical, report §29.13).  t_sample itself
             * is now armed AT the crossing (sample_gap), so nothing here
             * needs to wake early. */
            if (now >= t_sample) timeout = 0;
            else { int to = (int)(t_sample - now); if (to < timeout) timeout = to; }
        }
        if (t_busy && now >= t_busy) timeout = 0;
        else if (t_busy) { int to = (int)(t_busy - now); if (to < timeout) timeout = to; }
        if (ifd < 0 && t_dbpoll && now >= t_dbpoll) timeout = 0;
        else if (ifd < 0 && t_dbpoll) { int to = (int)(t_dbpoll - now); if (to < timeout) timeout = to; }
        if (ifd >= 0 && t_wdog && now >= t_wdog) timeout = 0;          /* v1.5: the watchdog tick */
        else if (ifd >= 0 && t_wdog) { int to = (int)(t_wdog - now); if (to < timeout) timeout = to; }
        if (t_retry && now >= t_retry) timeout = 0;
        else if (t_retry) { int to = (int)(t_retry - now); if (to < timeout) timeout = to; }
        if (t_mirror && now >= t_mirror) timeout = 0;
        else if (t_mirror) { int to = (int)(t_mirror - now); if (to < timeout) timeout = to; }
        /* 207 §7.1: the wall-clock probe deadline belongs in the wait - a
         * STALLED candidate-mode track otherwise notices the expiry only at
         * the next IDLE housekeeping tick (up to 30 s late for its
         * fallback-to-wall-clock transition); the housekeeping gate below
         * opens for it, so the wake is acted on immediately */
        if (probe_until && now >= probe_until) timeout = 0;
        else if (probe_until) { int to = (int)(probe_until - now); if (to < timeout) timeout = to; }
        if (timeout < 0) timeout = 0;

        struct pollfd pfd = { .fd = ifd, .events = POLLIN };
        if (wdog_only) pfd.events = 0;                 /* host test: starve inotify on purpose */
        poll(ifd >= 0 ? &pfd : NULL, ifd >= 0 ? 1 : 0, timeout);
        if (stop) break;
        now = mono_ms();

        /* ---- DB events (inotify) or the fallback poll tick */
        int db_evt = 0, wdog_evt = 0;
        if (ifd >= 0) {
            if (!wdog_only && (pfd.revents & POLLIN)) db_evt = inotify_drain();
            if (now >= t_wdog) {                     /* v1.5: the watchdog tick */
                /* 207 §7.1: a STALLED track does not hold the active
                 * cadence either (the v1.7 housekeeping precedent) - the
                 * watchdog rides the idle cadence until it resumes */
                t_wdog = now + (wdog_ms ? wdog_ms :
                                ((have && !cur.done && !stalled) ? HOUSE_MS : HOUSE_IDLE_MS));
                if (!db_evt) wdog_evt = 1;
                db_evt = 1;
            }
        } else if (now >= t_dbpoll) {
            db_evt = 1;                                   /* the polling fallback */
        }
        if (ifd < 0)
            t_dbpoll = now + ((have && !cur.done && !stalled) ? SAMPLE_MS : HOUSE_IDLE_MS);

        if (db_evt || (t_busy && now >= t_busy)) {
            t_busy = 0;
            int rc = newest(&nt);
            if (rc < 0 && last_rc >= 0) slog("database read failed (rc %d) - retrying", rc);
            last_rc = rc;
            if (rc < 0) t_busy = now + BUSY_RETRY_MS;                  /* journal busy: short backoff */
            if (rc == 1 && (!have || nt.rowid != cur.rowid)) {
                if (wdog_evt)
                    slog("watchdog caught a DB change the watch missed (rowid %lld) - inotify delivery is not working here",
                         (long long)nt.rowid);
                /* the previous track: abandoned before 30 s -> no entry at
                 * all (no S lines in 1.4); >= 30 s was written when it crossed */
                cur = nt; have = 1;
                cur.played_ms = 0;
                cur.last_sample_ms = now;
                stalled = 0;                       /* v1.6: a fresh track always samples */
                last_progress = now;
                t_sample = now + sample_gap(0);
                probe_until = (det_mode == -1) ? now + PROBE_MS : 0;
                clean(cur.artist, sizeof cur.artist);
                clean(cur.album, sizeof cur.album);
                clean(cur.title, sizeof cur.title);
                slog("now playing: %s - %s [%s] #%d len=%ds (from %s; %s)", cur.artist, cur.title, cur.album,
                     cur.trk, cur.length, cur.source, cur.path);
                if (!cur.artist[0] || !cur.title[0]) {
                    slog("skipped (no %s in tags or file name): %s", cur.artist[0] ? "title" : "artist", cur.path);
                    cur.done = 1;
                }
            }
        }

        /* ---- the playback sample (5 s while a track is pending; v1.6:
         *      skipped while the track is STALLED - see the housekeeping
         *      resume check below) */
        if (have && !cur.done && !stalled && now >= t_sample) {
            uint64_t elapsed = now - cur.last_sample_ms;
            probe_expired = probe_until && now >= probe_until;
            int run = playing_now();
            if (run != last_run) {
                if (det_mode == 1)
                    slog("audio %s (%s %d/s)", run ? "playing (counting playback time)" : "stopped/paused (not counted)", irq_name, irq_rate);
                else
                    slog("audio output %s", run ? "RUNNING (counting playback time)" : "not running (paused/stopped - not counted)");
                last_run = run;
                probe_until = (run && det_mode == -1) ? now + PROBE_MS : probe_until;
            }
            if (run) { cur.played_ms += elapsed; last_progress = now; }   /* the whole interval counted (coarse, spec 3.2) */
            cur.last_sample_ms = now;
            if (cur.played_ms >= SCROBBLE_MS) {
                write_entry(cur.artist, cur.album, cur.title, cur.trk,
                            cur.length > 0 ? cur.length : (int)(cur.played_ms / 1000));
                cur.done = 1;
                probe_until = 0;
            } else {
                /* v1.7: only a COUNTING sample
                 * fires at the threshold crossing (sample_gap).  A
                 * not-counting one re-arms at the FULL SAMPLE_MS: the 1.6
                 * code armed at now+remaining, so a paused track one
                 * sample short of the rule polled every 1 ms (a
                 * playing_now() /proc read per millisecond) until the
                 * stall deadline - the near-threshold storm. */
                t_sample = now + (run ? sample_gap(cur.played_ms) : (uint64_t)SAMPLE_MS);
                /* v1.6: no playback progress for STALL_MS -> stop sampling
                 * this track (a paused track must not hold the daemon at
                 * per-sample wakeups - and near the threshold the 1.5 code
                 * would have spun forever).  The housekeeping tick watches
                 * for the resume. */
                if (now - last_progress >= (uint64_t)STALL_MS) {
                    stalled = 1;
                    slog("track stalled (no playback for %d ms, %llu s counted) - idle until it resumes or a new track arrives",
                         STALL_MS, (unsigned long long)(cur.played_ms / 1000));
                }
            }
        }

        /* 207: the probe deadline is a
         * CANDIDATE-mode construct.  Once det_mode latches (the ALSA/irq
         * resolution inside playing_now(), or the wall-clock fallback
         * below), probe_until must not linger: the wait term above would
         * force poll(..., 0) for the REST of the track - the busy-spin
         * class, reintroduced (probe_until used to clear only at the
         * scrobble or the next track adoption).  Clearing it here is
         * exact: every remaining consumer (probe_expired, the
         * stalled-candidate housekeeping gate) is only read while
         * det_mode == -1, and the housekeeping transition to wall-clock
         * sets det_mode first - at most one extra armed iteration. */
        if (det_mode != -1 && probe_until) probe_until = 0;

        /* ---- housekeeping: the SD mount edge (2 stats + access, no SD I/O).
         * 207 §7.1: the gate ALSO opens for a stalled track's probe
         * deadline (the wait above wakes for it) so the fallback transition
         * fires ON time instead of at the next idle tick */
        if (now >= t_house ||
            (stalled && have && !cur.done && probe_until && now >= probe_until)) {
            int m = sd_mounted();
            if (m && !sd_present) {                   /* card inserted: deliver + mirror */
                slog("SD card mounted");
                if (flush_pending() == 1) pending_dirty = 0;
                if (status_dirty) mirror_status();
                if (pending_dirty) t_retry = now + RETRY_MS;
            }
            if (!m && sd_present) slog("SD card removed");
            /* v1.7: a stalled track that starts playing again resumes
             * sampling from THIS moment (the pause is not counted, exactly
             * like the sample path's not-counted intervals - conservative
             * by design: the resume instant is unknowable at tick
             * granularity, so it is never OVER-counted).  Riding the
             * housekeeping tick (idle cadence while stalled): the resume
             * is noticed within one tick.  The 60 s wall-clock probe
             * window is refreshed HERE too (the sample path is skipped
             * while stalled - 1.6 left probe_expired stale, so a stalled
             * candidate-mode track sat at "paused" forever instead of
             * falling back to wall-clock counting at the deadline). */
            if (stalled && have && !cur.done) {
                probe_expired = probe_until && now >= probe_until;
                if (playing_now()) {
                    stalled = 0;
                    cur.last_sample_ms = now;         /* the stall itself is not counted */
                    last_progress = now;
                    t_sample = now + sample_gap(cur.played_ms);
                    slog("playback resumed after a stall - counting again (at %llu s of the 30 s rule)",
                         (unsigned long long)(cur.played_ms / 1000));
                }
            }
            sd_present = m;
            t_house = now + (active ? HOUSE_MS : HOUSE_IDLE_MS);
        }

        /* ---- pending delivery retry while queued and mounted */
        if (t_retry && now >= t_retry) {
            t_retry = 0;
            if (pending_dirty) {
                if (flush_pending() == 1) pending_dirty = 0;
                if (pending_dirty) t_retry = now + RETRY_MS;
            }
        }

        /* ---- the status mirror: dirty + mounted + rate-limited */
        if (status_dirty && sd_present && !t_mirror) t_mirror = now + MIRROR_MS;
        if (t_mirror && now >= t_mirror) {
            t_mirror = 0;
            if (status_dirty && sd_present) mirror_status();
        }
    }
    slog("stop");
    lock_release();              /* 207 §7.5: only ever OUR lock (lock_owned) */
    return 0;
}
