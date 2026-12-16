/*
 * scrobbled - offline scrobbler for the Oriolus DPS-L2 (HiBy x30 platform)
 *
 * No player patching: hiby_player writes every track it opens into
 * HISTORY_TABLE of /data/usrlocal_media.db synchronously at track start
 * (lg_music_player_update_history_record -> lg_update_music_db_history_table
 * -> DELETE old row + INSERT, so a (re)started track always gets a new max rowid).
 *
 * Loop (1 s):
 *   - newest HISTORY_TABLE row changed  -> new track started now
 *   - audio being played this second    -> count one second of real playback
 *     (ALSA status if present, else the audio DMA interrupt rate in
 *     /proc/interrupts; pauses / stops are not counted) - see playing_now()
 *   - played >= min(length/2, 240 s) and length >= 30 s -> append one line to
 *     the Audioscrobbler portable log (.scrobbler.log, Rockbox format), which
 *     last.fm / Libre.fm uploaders (e.g. "Open Scrobbler", "rockbox scrobbler
 *     log uploader", web tools) accept.  The line is kept in the player's
 *     internal memory (/data/mod) and delivered to the SD card's
 *     .scrobbler.log whenever a card is in - see "the log" below.
 *
 * Track length: not stored by the player; read from the file header
 * (FLAC, WAV, DSF, DFF, MP3 Xing/VBRI/CBR, M4A/ALAC mvhd) or, for CUE tracks,
 * from end_time - begin_time.
 *
 * Clock (the log uses UTC unix timestamps, so the clock must be right):
 *   create settime.txt in the SD card root (e.g. over USB), one line
 *       2026-12-01 18:30            (UTC)
 *       2026-12-01 18:30:00 +03:00  (local time with its UTC offset; also +0300, UTC+3)
 *   Within ~5 s of the card being mounted the system clock and the RTC are set
 *   and the file is replaced by settime_done.txt (or settime_error.txt).
 *   The current time is also saved to /data/mod/clock every hour; if the clock
 *   is ever found behind that (RTC lost power) it is moved forward to it.
 *
 * usage: scrobbled [-d db] [-o sd-logfile] [-a alsa-status-glob] [-s sddir]
 *                  [-c clockfile] [-m statedir (/data/mod)] [-n] [-f] [-v]
 *   -n  clock only (no scrobbling)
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
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/ioctl.h>
#include <linux/rtc.h>
#include "minisql.h"
#include "tags.h"

static const char *db_path  = "/data/usrlocal_media.db";
static const char *log_path = NULL;              /* default: SD card, fallback /data */
static int verbose = 0;
static const char *alsa_glob = "/proc/asound/card*/pcm*p/sub*/status";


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
 * 3. neither found: count wall-clock time (pauses then count too).            */

static void slog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static const char *irq_names[] = { "jz-asoc-aic", "pdma_desc", "pdma", NULL };
static const char *irq_file = "/proc/interrupts";
static int det_mode = -1;                  /* -1 probing, 0 alsa, 1 irq, 2 wall clock (keeps probing) */
static char irq_name[32];
static unsigned long long irq_last;
static int irq_rate;                       /* last delta, for the status log */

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

/* 1 = audio is being played this second, 0 = not.
 * Probing: every irq_names line is sampled; the first one that starts counting
 * (highest priority if several do in the same second) becomes the detector.
 * If none exists, or none moves within 60 s of playback start, wall-clock time
 * is counted instead. */
static int playing_now(void)
{
    static unsigned long long base[8];
    static int have[8], probe_s, probed;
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
    if (!any || ++probe_s >= 60) {
        det_mode = 2;
        slog("playback detection: no audio interrupt moved - counting wall-clock time (pauses count too)");
        return 1;
    }
    return 0;
}

/* --------------------------------------------------------------- the log */

static void clean(char *s)          /* tabs/newlines would break the log format */
{
    for (; *s; s++) if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
}

/*
 * Where scrobbles go.  The DPS-L2 has no user storage of its own: USB mass
 * storage exports only the SD card(s); /data is a small UBIFS partition on the
 * system NAND, reachable only over adb.  So:
 *   1. every scrobble is first appended to the player's internal memory:
 *        /data/mod/scrobbler.log      permanent copy (trimmed to ~512 KB)
 *        /data/mod/scrobbler.pending  not yet delivered to the SD card
 *   2. the pending lines are appended to the SD card log as soon as a card is
 *      mounted (right away, or within ~5 s of inserting one later), then the
 *      pending file is removed.  Nothing is lost when playing without a card,
 *      and deleting the SD log after uploading never brings old entries back.
 *
 * Timestamps (Rockbox convention): the player's clock is not reliable (the RTC
 * loses the time / falls back across reboots), and Last.fm rejects scrobbles
 * dated in the future or more than 2 weeks back.  So:
 *   - clock trusted -> <SD>/.scrobbler.log, #TZ/UTC, real UTC start time
 *   - otherwise     -> <SD>/.scrobbler-timeless.log, #TZ/UNKNOWN, timestamp 0;
 *     uploaders that support timeless logs assign the times themselves (counting
 *     back from the upload, using the track lengths)
 * The clock is trusted only after settime.txt was applied during this boot (and
 * as long as it is not seen jumping backwards), or always with
 * /data/mod/clock_ok (touch it if the clock is known to be right).
 *
 * Status log: <state_dir>/scrobbled.log (start, database, now playing, every
 * scrobble or skip with the reason, SD delivery, clock), mirrored to the SD card
 * dpsmod/ folder with the other mod logs.
 */
#define HDR_TIMED    "#AUDIOSCROBBLER/1.1\n#TZ/UTC\n#CLIENT/DPS-L2 scrobbled 1.3\n"
#define HDR_TIMELESS "#AUDIOSCROBBLER/1.1\n#TZ/UNKNOWN\n#CLIENT/DPS-L2 scrobbled 1.3\n"
static const char *state_dir = "/data/mod";                /* -m */
static char int_log[256];                                   /* state_dir/scrobbler.log */
static char pend_timed[256], pend_tless[256];               /* state_dir/scrobbler{,-timeless}.pending */
static char old_log[256];                                   /* state_dir/../.scrobbler.log (v1.0 fallback) */
static char stat_log[256];                                  /* state_dir/scrobbled.log */
#define INT_LOG_MAX  (512 * 1024)
#define STAT_LOG_MAX (64 * 1024)
static const char *sd_dir   = "/mnt/sd_0";
static int clock_trusted;       /* settime.txt applied this boot, or /data/mod/clock_ok */
static char clock_ok_flag[256]; /* state_dir/clock_ok */

/* status log: always written (not only with -v), one line per event */
__attribute__((format(printf, 1, 2))) static void slog(const char *fmt, ...);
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
        fprintf(f, "%s UTC up=%lds%s ", ts, (long)up.tv_sec, clock_trusted ? "" : " (clock untrusted)");
        va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
        fputc('\n', f);
        fclose(f);
    }
    if (verbose) { va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr); }
}

/* card really mounted (not just the empty mount-point dir on the rw rootfs) */
static int sd_mounted(void)
{
    struct stat sd, mnt;
    char parent[256];
    snprintf(parent, sizeof parent, "%s/..", sd_dir);
    return stat(sd_dir, &sd) == 0 && S_ISDIR(sd.st_mode) && stat(parent, &mnt) == 0 &&
           sd.st_dev != mnt.st_dev && access(sd_dir, W_OK) == 0;
}

/* header: NULL = none, else written when the file is new/empty */
static int append_lines(const char *path, const char *buf, size_t n, const char *header)
{
    struct stat st;
    int fresh = stat(path, &st) != 0 || st.st_size == 0;
    FILE *f = fopen(path, "a");
    if (!f) { slog("cannot open %s: %s", path, strerror(errno)); return -1; }
    if (header && fresh) fputs(header, f);
    int ok = fwrite(buf, 1, n, f) == n;
    ok &= fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok &= fclose(f) == 0;
    return ok ? 0 : -1;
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
    if (p && append_lines(tmp, p + 1, n - (p + 1 - b), HDR_TIMED) == 0) rename(tmp, int_log);
    free(b);
}

/* one pending queue -> its SD card log; 1 = delivered, 0 = nothing / no card, -1 = error */
static int flush_one(const char *pend, const char *name, const char *header)
{
    struct stat st;
    if (stat(pend, &st) || st.st_size == 0) return 0;
    char sdlog[256];
    if (log_path) snprintf(sdlog, sizeof sdlog, "%s%s", log_path, strcmp(name, ".scrobbler.log") ? ".timeless" : "");
    else if (sd_mounted()) snprintf(sdlog, sizeof sdlog, "%s/%s", sd_dir, name);
    else return 0;
    size_t n; char *b = slurp(pend, &n);
    if (!b) return -1;
    int rc = append_lines(sdlog, b, n, header);
    free(b);
    if (rc) return -1;
    unlink(pend);
    sync();
    slog("delivered %zu bytes -> %s", n, sdlog);
    return 1;
}

/* status log -> <SD>/dpsmod/scrobbled.log when it changed (called every 60 s) */
static void mirror_status(void)
{
    static off_t last_size = -1;
    struct stat st;
    if (log_path || stat(stat_log, &st) || st.st_size == last_size || !sd_mounted()) return;
    char dir[256], dst[300];
    snprintf(dir, sizeof dir, "%s/dpsmod", sd_dir);
    mkdir(dir, 0755);
    snprintf(dst, sizeof dst, "%s/scrobbled.log", dir);
    size_t n; char *b = slurp(stat_log, &n);
    if (!b) return;
    FILE *f = fopen(dst, "w");
    if (f) {
        fwrite(b, 1, n, f);
        if (fclose(f) == 0) last_size = st.st_size;
    }
    free(b);
}

static int flush_pending(void)
{
    int a = flush_one(pend_timed, ".scrobbler.log", HDR_TIMED);
    int b = flush_one(pend_tless, ".scrobbler-timeless.log", HDR_TIMELESS);
    return a < 0 || b < 0 ? -1 : a > 0 || b > 0;
}

/* v1.0 wrote to /data/.scrobbler.log when no card was in: queue those lines */
static void migrate_old_log(void)
{
    size_t n; char *b = slurp(old_log, &n);
    if (!b) return;
    char *out = malloc(n + 1); size_t m = 0;
    for (char *l = b; out && *l; ) {
        char *e = strchr(l, '\n'); size_t ln = e ? (size_t)(e - l + 1) : strlen(l);
        if (*l != '#') { memcpy(out + m, l, ln); m += ln; }
        l += ln;
    }
    if (out && (m == 0 || (append_lines(int_log, out, m, HDR_TIMED) == 0 && append_lines(pend_timed, out, m, NULL) == 0))) {
        unlink(old_log);
        slog("migrated %zu bytes from %s", m, old_log);
    }
    free(out); free(b);
    sync();
}

static void write_entry(const char *artist, const char *album, const char *title, int trk, int len, time_t start, char rating)
{
    char line[2048], tn[12] = "";
    long ts = clock_trusted ? (long)start : 0;
    if (trk > 0) snprintf(tn, sizeof tn, "%d", trk);
    /* artist album title tracknum length rating timestamp mbid */
    int n = snprintf(line, sizeof line, "%s\t%s\t%s\t%s\t%d\t%c\t%ld\t\n", artist, album, title, tn, len, rating, ts);
    if (n < 0 || n >= (int)sizeof line) { slog("entry too long - skipped: %s - %s", artist, title); return; }
    mkdir(state_dir, 0755);
    append_lines(int_log, line, n, HDR_TIMED);
    const char *pend = ts ? pend_timed : pend_tless;
    if (append_lines(pend, line, n, NULL)) slog("cannot queue scrobble in %s", pend);
    trim_int_log();
    int d = flush_pending();
    slog("%s %s - %s [%s] len=%ds ts=%ld -> %s%s", rating == 'L' ? "SCROBBLED" : "logged as skipped (S, not scrobbled):",
         artist, title, album, len, ts,
         ts ? ".scrobbler.log" : ".scrobbler-timeless.log",
         d == 1 ? " (on SD card)" : d < 0 ? " (SD write failed, kept in queue)" : " (queued, no SD card)");
}

/* ------------------------------------------------------------------ clock */

static const char *clock_save = "/data/mod/clock";
#define CLOCK_VALID 1609459200L      /* 2021-01-01 00:00 UTC: earlier = never set */

static int two(const char **s)
{
    if (!isdigit((unsigned char)(*s)[0])) return -1;
    int v = *(*s)++ - '0';
    if (isdigit((unsigned char)**s)) v = v * 10 + *(*s)++ - '0';
    return v;
}

/* "YYYY-MM-DD HH:MM[:SS] [UTC|GMT|Z][+-HH[[:]MM]]" -> UTC epoch; NULL or error text */
static const char *parse_time(const char *s, time_t *out)
{
    int Y, M, D, h, m, sec = 0, n = 0;
    while (*s && isspace((unsigned char)*s)) s++;
    if (sscanf(s, "%4d-%2d-%2d%*[ T]%2d:%2d%n", &Y, &M, &D, &h, &m, &n) < 5 || !n)
        return "expected YYYY-MM-DD HH:MM[:SS] [+HH:MM]";
    s += n;
    if (*s == ':') { s++; if ((sec = two(&s)) < 0) return "bad seconds"; }
    while (*s == ' ' || *s == '\t') s++;
    if (!strncasecmp(s, "UTC", 3) || !strncasecmp(s, "GMT", 3)) s += 3;
    else if (*s == 'Z' || *s == 'z') s++;
    long off = 0;
    if (*s == '+' || *s == '-') {
        int sign = *s++ == '-' ? -1 : 1, oh, om = 0;
        if ((oh = two(&s)) < 0) return "bad UTC offset";
        if (*s == ':') s++;
        if (isdigit((unsigned char)*s) && (om = two(&s)) < 0) return "bad UTC offset";
        if (oh > 14 || om > 59) return "UTC offset out of range";
        off = sign * (oh * 3600L + om * 60L);
    }
    while (*s && isspace((unsigned char)*s)) s++;
    if (*s) return "unexpected text after the time";
    if (Y < 2021 || Y > 2099 || M < 1 || M > 12 || D < 1 || D > 31 || h > 23 || m > 59 || sec > 59)
        return "date/time out of range";
    struct tm tm = { .tm_sec = sec, .tm_min = m, .tm_hour = h, .tm_mday = D,
                     .tm_mon = M - 1, .tm_year = Y - 1900 };
    time_t t = timegm(&tm);
    if (t == (time_t)-1) return "invalid date";
    *out = t - off;
    return NULL;
}

/* system clock + RTC (UTC, read back by the kernel at boot: rtc hctosys) */
static int set_clock(time_t t, char *msg, size_t msz)
{
    struct timeval tv = { .tv_sec = t };
    if (settimeofday(&tv, NULL)) { snprintf(msg, msz, "settimeofday: %s", strerror(errno)); return -1; }
    const char *rtc = "no RTC device";
    int fd = open("/dev/rtc0", O_RDONLY);
    if (fd < 0) fd = open("/dev/rtc", O_RDONLY);
    if (fd >= 0) {
        struct tm g;
        gmtime_r(&t, &g);
        struct rtc_time rt = { .tm_sec = g.tm_sec, .tm_min = g.tm_min, .tm_hour = g.tm_hour,
                               .tm_mday = g.tm_mday, .tm_mon = g.tm_mon, .tm_year = g.tm_year,
                               .tm_wday = g.tm_wday, .tm_yday = g.tm_yday };
        rtc = ioctl(fd, RTC_SET_TIME, &rt) ? strerror(errno) : "ok";
        close(fd);
    }
    snprintf(msg, msz, "RTC: %s", rtc);
    return 0;
}

static void save_clock(void)
{
    time_t now = time(NULL);
    if (now < CLOCK_VALID) return;
    FILE *f = fopen(clock_save, "w");
    if (f) { fprintf(f, "%ld\n", (long)now); fclose(f); }
}

static void restore_clock(void)       /* RTC reset (battery fully drained)? don't go back in time */
{
    long saved = 0;
    FILE *f = fopen(clock_save, "r");
    if (!f) return;
    if (fscanf(f, "%ld", &saved) != 1) saved = 0;
    fclose(f);
    char msg[128];
    if (saved >= CLOCK_VALID && time(NULL) < saved && set_clock(saved, msg, sizeof msg) == 0)
        slog("clock was behind the last saved time (RTC lost time?), moved forward to %ld (%s)", saved, msg);
}

/* settime.txt in the SD root (vfat lookups are case-insensitive) */
static void check_settime(void)
{
    static const char *names[] = { "settime.txt", "settime.txt.txt" };
    char path[256], out[256], buf[256], txt[128], msg[160];
    FILE *f = NULL;
    for (unsigned i = 0; i < sizeof names / sizeof *names && !f; i++) {
        snprintf(path, sizeof path, "%s/%s", sd_dir, names[i]);
        f = fopen(path, "rb");
    }
    if (!f) return;
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    /* UTF-8 (with/without BOM) or UTF-16LE/BE with BOM (old Notepad "Unicode") */
    size_t j = 0, i = 0;
    int step = 1, lo = 0;
    if (n >= 2 && (uint8_t)buf[0] == 0xFF && (uint8_t)buf[1] == 0xFE) { step = 2; i = 2; lo = 0; }
    else if (n >= 2 && (uint8_t)buf[0] == 0xFE && (uint8_t)buf[1] == 0xFF) { step = 2; i = 2; lo = 1; }
    else if (n >= 3 && !memcmp(buf, "\xEF\xBB\xBF", 3)) i = 3;
    for (; i + (step - 1) < n && j < sizeof txt - 1; i += step) {
        char c = buf[i + lo];
        if (c == '\n' || c == '\r') { if (j) break; else continue; }   /* first non-empty line */
        txt[j++] = c;
    }
    txt[j] = 0;

    time_t t;
    const char *err = parse_time(txt, &t);
    int ok = !err && set_clock(t, msg, sizeof msg) == 0;
    if (!ok && !err) err = msg;
    snprintf(out, sizeof out, "%s/%s", sd_dir, ok ? "settime_done.txt" : "settime_error.txt");
    FILE *o = fopen(out, "w");
    if (o) {
        if (ok) {
            char ts[64];
            strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S UTC", gmtime(&t));
            fprintf(o, "clock set to %s from \"%s\" (%s)\r\n", ts, txt, msg);
        } else {
            fprintf(o, "\"%s\": %s\r\n", txt, err);
            if (err != msg)                    /* parse error, not a clock/RTC failure */
                fputs("format: YYYY-MM-DD HH:MM[:SS] [+HH:MM]   e.g. 2026-12-01 18:30 +03:00\r\n"
                      "(without an offset the time is taken as UTC)\r\n", o);
        }
        fclose(o);
    }
    unlink(path);
    sync();
    if (ok) { save_clock(); clock_trusted = 1; }
    slog("settime \"%s\": %s%s", txt, ok ? msg : err,
         ok && !strpbrk(txt + 10, "+-Zz") && !strcasestr(txt, "UTC") && !strcasestr(txt, "GMT")
            ? " - no UTC offset given, taken as UTC (local time needs e.g. +03:00)" : "");
}

/* ------------------------------------------------------------------- main */

struct track {
    int64_t rowid;
    char path[1024], title[512], album[512], artist[512];
    char dbpath[1024];          /* as stored by the player: "a:\dir\file.flac" */
    const char *source;         /* where artist/title came from */
    int length, played, done, trk;
    time_t start;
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
    if (!t->artist[0]) {
        /* folder playback: the player stores only the file name - read the file's tags */
        static struct tags tg;
        read_tags(t->path, &tg);
        snprintf(t->artist, sizeof t->artist, "%s", tg.artist);
        snprintf(t->title, sizeof t->title, "%s", tg.title);
        snprintf(t->album, sizeof t->album, "%s", tg.album);
        t->trk = tg.track;
        t->length = tg.length;
        t->source = tg.source ? tg.source : "no tags";
    }
    if (t->length < 0 || end > begin) t->length = track_length(t->path, begin, end);
    return 1;
}

static volatile sig_atomic_t stop;
static void on_sig(int s) { (void)s; stop = 1; }

int main(int argc, char **argv)
{
    int fg = 0, clock_only = 0, c;
    while ((c = getopt(argc, argv, "d:o:a:i:s:c:m:nfv")) != -1) switch (c) {
        case 'd': db_path = optarg; break;
        case 'o': log_path = optarg; break;
        case 'a': alsa_glob = optarg; break;
        case 'i': irq_file = optarg; break;
        case 's': sd_dir = optarg; break;
        case 'c': clock_save = optarg; break;
        case 'm': state_dir = optarg; break;
        case 'n': clock_only = 1; break;
        case 'f': fg = 1; break;
        case 'v': verbose = 1; fg = 1; break;
        default: fprintf(stderr, "usage: %s [-d db] [-o log] [-s sddir] [-c clockfile] [-m statedir] [-n] [-f] [-v]\n", argv[0]); return 2;
    }
    snprintf(int_log, sizeof int_log, "%s/scrobbler.log", state_dir);
    snprintf(pend_timed, sizeof pend_timed, "%s/scrobbler.pending", state_dir);
    snprintf(pend_tless, sizeof pend_tless, "%s/scrobbler-timeless.pending", state_dir);
    snprintf(old_log, sizeof old_log, "%s/../.scrobbler.log", state_dir);
    snprintf(stat_log, sizeof stat_log, "%s/scrobbled.log", state_dir);
    snprintf(clock_ok_flag, sizeof clock_ok_flag, "%s/clock_ok", state_dir);
    if (!fg && daemon(0, 0)) return 1;
    signal(SIGTERM, on_sig); signal(SIGINT, on_sig);
    mkdir(state_dir, 0755);

    struct track cur = {0}, nt;
    int have = 0, baseline = 0, last_rc = 99, last_alsa = -1;
    unsigned tick = 0;
    time_t last_now = 0;

    clock_trusted = access(clock_ok_flag, F_OK) == 0;
    slog("scrobbled 1.3 start%s: db %s, SD %s (%s), timestamps %s", clock_only ? " (clock only)" : "",
         db_path, sd_dir, sd_mounted() ? "mounted" : "no card yet",
         clock_trusted ? "real (clock_ok)" : "0 until settime.txt is applied -> .scrobbler-timeless.log");
    restore_clock();
    if (!clock_only) migrate_old_log();
    while (!stop) {
        sleep(1);
        time_t now = time(NULL);
        if (last_now && now + 5 < last_now && clock_trusted && access(clock_ok_flag, F_OK)) {
            clock_trusted = 0;
            slog("clock jumped back %lds - timestamps untrusted again", (long)(last_now - now));
        }
        last_now = now;
        if (tick % 5 == 0) { check_settime(); if (!clock_only) flush_pending(); }
        if (tick % 60 == 30) mirror_status();
        if (++tick % 3600 == 0) save_clock();
        if (clock_only) continue;
        if (!baseline) {                    /* ignore whatever was newest at boot */
            int rc = newest(&cur);
            if (rc != last_rc) {
                if (rc == 1) slog("database ok, newest history row %lld (not scrobbled: was there at boot)", (long long)cur.rowid);
                else if (rc == 0) slog("database ok, history empty");
                else slog("database not readable yet (rc %d), retrying", rc);
                last_rc = rc;
            }
            if (rc == 1) { cur.done = 1; have = 1; baseline = 1; }
            else if (rc == 0) baseline = 1;
            continue;
        }
        int rc = newest(&nt);
        if (rc < 0 && last_rc >= 0) slog("database read failed (rc %d) - retrying", rc);
        last_rc = rc;
        if (rc == 1 && (!have || nt.rowid != cur.rowid)) {
            if (have && !cur.done) {
                slog("skipped (track changed after %ds of playback, needed %ds): %s - %s",
                     cur.played, cur.length > 0 ? (cur.length / 2 < 240 ? cur.length / 2 : 240) : 240,
                     cur.artist, cur.title);
                if (cur.played >= 5)          /* like Rockbox/Sony: an S line, ignored by uploaders */
                    write_entry(cur.artist, cur.album, cur.title, cur.trk, cur.length > 0 ? cur.length : cur.played, cur.start, 'S');
            }
            nt.start = now;
            cur = nt; have = 1;
            clean(cur.artist); clean(cur.album); clean(cur.title);
            slog("now playing: %s - %s [%s] #%d len=%ds (from %s; %s)", cur.artist, cur.title, cur.album,
                 cur.trk, cur.length, cur.source, cur.path);
            if (!cur.artist[0] || !cur.title[0]) {
                slog("skipped (no %s in tags or file name): %s", cur.artist[0] ? "title" : "artist", cur.path);
                cur.done = 1;
            } else if (cur.length > 0 && cur.length < 30) {
                slog("skipped (shorter than 30 s): %s - %s", cur.artist, cur.title);
                cur.done = 1;
            }
        }
        if (!have || cur.done) continue;
        int run = playing_now();
        if (run != last_alsa) {
            if (det_mode == 1)
                slog("audio %s (%s %d/s)", run ? "playing (counting playback time)" : "stopped/paused (not counted)", irq_name, irq_rate);
            else
                slog("audio output %s", run ? "RUNNING (counting playback time)" : "not running (paused/stopped - not counted)");
            last_alsa = run;
        }
        if (run) cur.played++;
        int need = cur.length > 0 ? (cur.length / 2 < 240 ? cur.length / 2 : 240) : 240;
        if (cur.played >= need) {
            write_entry(cur.artist, cur.album, cur.title, cur.trk, cur.length > 0 ? cur.length : cur.played, cur.start, 'L');
            cur.done = 1;
        }
    }
    slog("stop");
    return 0;
}
