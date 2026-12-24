/*
 * dpsmod-keymapd - the button-remapping daemon (build 207, report §33.6,
 * report §33.6).
 *
 * The stock kernel has uinput built in (uinput_init is an initcall; the
 * rootfs carries no .ko files at all) and the player opens EVERY
 * /dev/input/event* device that passes its EVIOCGBIT(0,4)&6 filter and
 * dispatches by EVIOCGNAME - it does not stop at the first "gpio-keys"
 * (report §33.6, FUN_004852e0).  So the daemon:
 *
 *   1. loads the keymap (same files, same rules as the shipped read()
 *      hook in libdpsmod/keymap.inc),
 *   2. creates a uinput virtual device NAMED "gpio-keys" - a first-class
 *      registrant in the player's scan,
 *   3. only then EVIOCGRABs the real gpio-keys device, silencing it for
 *      every other reader (the player keeps its already-open fd: the
 *      open succeeds while grabbed, reads just deliver nothing),
 *   4. pumps events: EV_KEY codes translate through the map, "none"
 *      drops the event, everything else is forwarded verbatim.
 *
 * Failure semantics are kernel-owned, not code: if the daemon dies, the
 * grab auto-releases (EVIOCGRAB is released when the grabbing fd closes)
 * and the player's own fd resumes delivering STOCK codes - the failure
 * surface is losing the remapping, never losing input.  Any failure
 * BEFORE the grab exits without touching the stock pipeline at all
 * (create-before-grab ordering is asserted by the test battery).
 *
 * The virtual device carries a magic input_id (vendor 0x4B4D 'KM',
 * product 0x0001, from the shared keymap_ids.h) so the read() hook -
 * which runs as the FALLBACK when this daemon is not alive - can
 * recognize the virtual fd via EVIOCGID and go passive on it instead
 * of translating its already-translated events a second time.  The
 * 207 pair flip wired BOTH halves: the hook recognizes the magic id
 * per-fd AND probes this daemon's LIVE-HELD marker flock (the lock
 * below) - a crashed daemon releases the flock with its last fd, so a
 * stale marker file can never leave the hook passive (the hook is the
 * active translator again the moment the daemon dies).
 *
 * Hardening over the hook's parser (the hardening list, applied
 * where it applies to the daemon): overlong lines are REJECTED (not
 * silently truncated), a third token on a line rejects the line, and a
 * map that would leave NEITHER enter NOR return working (both mapped
 * to none) is refused as a whole - the previous map stays active and
 * the internal copy is NOT overwritten with the refused file.
 *
 * Test seam: -DKEYMAPD_TEST removes the kernel device layer entirely
 * (the test driver TU supplies kd_open_real/kd_uinput_create/kd_grab/
 * kd_release/kd_read_event/kd_emit/kd_poll/kd_now/kd_player_running),
 * points the SD-mount predicate at a marker file (KM_TEST_SD_FILE, the
 * scrobbler pattern) and lets the caller override KM_SD/KM_INT/KD_LOG/
 * KD_MARKER paths.  Production defines none of it.
 */
#include <dirent.h>
#include <errno.h>
#include <sys/file.h>                       /* flock - the marker is LIVE-HELD (below) */
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <linux/input.h>
#ifndef KEYMAPD_TEST
#include <linux/uinput.h>          /* the production device layer only; the test
                                     * driver replaces it, and keeps compiling on
                                     * libc targets without the uapi header */
#endif

#ifndef MODDIR
#define MODDIR   "/data/.dpsmod"
#endif
#ifndef KM_SD
#define KM_SD    "/mnt/sd_0/.dpsmod/keymap.txt"
#endif
#ifndef KM_INT
#define KM_INT   MODDIR "/keymap.txt"
#endif
#ifndef KD_LOG
#define KD_LOG   MODDIR "/keymapd.log"
#endif
#ifndef KD_MARKER
#define KD_MARKER MODDIR "/keymapd.on"
#endif
#ifndef KD_UINPUT
#define KD_UINPUT "/dev/uinput"
#endif
#ifndef KD_INPUT_DIR
#define KD_INPUT_DIR "/dev/input"
#endif

#define KD_VERSION     "1.0"
#define KD_POLL_MS     1000                    /* wake for the reload path */
#define KD_REFRESH_S   2                        /* map recheck throttle (hook parity) */
#define KD_LINE_MAX    128                     /* hook parity; longer lines are REJECTED */
#define KD_NAME        "gpio-keys"
/* the magic input_id + the marker NAME live in the SHARED header (the
 * read() hook includes the same file - keymap_ids.h - so the virtual-fd
 * recognition and the liveness marker can never fork between the two
 * sides of the pipeline). */
#include "keymap_ids.h"
#define KD_ID_VENDOR   KMID_VENDOR
#define KD_ID_PRODUCT  KMID_PRODUCT

/*
 * The target layout: the device kernel's input_event is exactly
 * time_t(4) + usec(4) + type(2) + code(2) + value(4) = 16 bytes.  The
 * production build (mipsel, the device libc) asserts it; the host test
 * build legitimately sees a different (64-bit timeval) layout, and the
 * TARGET-arch test lane (zig mipsel, run under qemu by the wall)
 * compiles the same 16-byte events the fixtures exchange.
 */
#ifndef KEYMAPD_TEST
_Static_assert(sizeof(struct input_event) == 16, "unexpected input_event layout");
#endif

/* ------------------------------------------------------------------ */
/* the device layer (kernel in production; the test driver under seam) */

#ifdef KEYMAPD_TEST
/* the test driver TU supplies these; the production kernel layer is
 * compiled out entirely (including the uinput struct/ioctl usage) */
int  kd_open_real(void);                              /* scan KD_INPUT_DIR for KD_NAME */
int  kd_uinput_create(const char *name);              /* legacy uinput API; EV_KEY + codes */
int  kd_grab(int fd);                                 /* EVIOCGRAB 1 */
void kd_release(int fd);                              /* EVIOCGRAB 0 */
int  kd_read_event(int fd, struct input_event *ev);    /* 0 ok, <0 error */
int  kd_emit(int ufd, const struct input_event *ev);   /* 0 ok, <0 error */
int  kd_poll(int fd, int timeout_ms);                  /* 1 ready, 0 timeout, -2 = scenario end */
void kd_now(struct timespec *ts);                     /* CLOCK_MONOTONIC (fake under test) */
int  kd_player_running(void);                         /* guard: refuse a post-boot (re)start */
#else
static int  kd_open_real(void);
static int  kd_uinput_create(const char *name);
static int  kd_grab(int fd);
static void kd_release(int fd);
static int  kd_read_event(int fd, struct input_event *ev);
static int  kd_emit(int ufd, const struct input_event *ev);
static int  kd_poll(int fd, int timeout_ms);
static void kd_now(struct timespec *ts);
static int  kd_player_running(void);
#endif

#ifndef KEYMAPD_TEST
/* -------------------------------------------------- production devices */

static int kd_open_real(void)
{
    DIR *d = opendir(KD_INPUT_DIR);
    if (!d) return -1;
    int found = -1;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (strncmp(de->d_name, "event", 5)) continue;
        char path[256];
        snprintf(path, sizeof path, KD_INPUT_DIR "/%s", de->d_name);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        char name[64] = "";
        if (ioctl(fd, EVIOCGNAME(sizeof name - 1), name) >= 0 &&
            !strcmp(name, KD_NAME)) {
            /* the VIRTUAL device carries the magic id - never grab ourselves */
            struct input_id id;
            if (ioctl(fd, EVIOCGID, &id) == 0 &&
                id.vendor == KD_ID_VENDOR && id.product == KD_ID_PRODUCT) {
                close(fd);
                continue;
            }
            found = fd;
            break;
        }
        close(fd);
    }
    closedir(d);
    return found;
}

static int kd_uinput_create(const char *name)
{
    int fd = open(KD_UINPUT, O_WRONLY);
    if (fd < 0) return -1;
    if (ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0 ||
        ioctl(fd, UI_SET_EVBIT, EV_SYN) < 0) { close(fd); return -1; }
    for (int code = 1; code <= KEY_MAX; code++)      /* raw-code targets: all of them */
        if (ioctl(fd, UI_SET_KEYBIT, code) < 0) { close(fd); return -1; }
    struct uinput_user_dev u;
    memset(&u, 0, sizeof u);
    snprintf(u.name, sizeof u.name, "%s", name);
    u.id.bustype = BUS_HOST;
    u.id.vendor  = KD_ID_VENDOR;
    u.id.product = KD_ID_PRODUCT;
    u.id.version = 1;
    if (write(fd, &u, sizeof u) != (ssize_t)sizeof u) { close(fd); return -1; }
    if (ioctl(fd, UI_DEV_CREATE) < 0) { close(fd); return -1; }
    return fd;
}

static int kd_grab(int fd)
{
    int one = 1;
    return ioctl(fd, EVIOCGRAB, &one);
}

static void kd_release(int fd)
{
    int zero = 0;
    ioctl(fd, EVIOCGRAB, &zero);
}

static int kd_read_event(int fd, struct input_event *ev)
{
    ssize_t r = read(fd, ev, sizeof *ev);
    return r == (ssize_t)sizeof *ev ? 0 : (r == 0 ? 1 : -1);   /* 1 = EOF (device gone) */
}

static int kd_emit(int ufd, const struct input_event *ev)
{
    return write(ufd, ev, sizeof *ev) == (ssize_t)sizeof *ev ? 0 : -1;
}

static int kd_poll(int fd, int timeout_ms)
{
    struct pollfd p = { fd, POLLIN, 0 };
    int r = poll(&p, 1, timeout_ms);
    if (r > 0) return p.revents & (POLLERR | POLLHUP | POLLNVAL) ? -1 : 1;
    return r;                                       /* 0 timeout, -1 error */
}

static void kd_now(struct timespec *ts)
{
    clock_gettime(CLOCK_MONOTONIC, ts);
}

static int kd_player_running(void)
{
    for (int pid = 1; pid < 65536; pid++) {
        char p[64], comm[64];
        snprintf(p, sizeof p, "/proc/%d/comm", pid);
        int fd = open(p, O_RDONLY);
        if (fd < 0) continue;
        ssize_t r = read(fd, comm, sizeof comm - 1);
        close(fd);
        if (r > 0) {
            comm[r] = 0;
            if (strstr(comm, "hiby_player")) return 1;
        }
    }
    return 0;
}

#else /* KEYMAPD_TEST: the device layer lives in the test driver TU */
#endif

/* ------------------------------------------------------------------ */
/* logging: one small state-dir log, truncated at start */

#ifdef KEYMAPD_TEST
char kd_log_buf[8192];                              /* the battery asserts on this */
#else
static FILE *kd_logf;
#endif

static void kd_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void kd_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
#ifdef KEYMAPD_TEST
    size_t l = strlen(kd_log_buf);
    vsnprintf(kd_log_buf + l, sizeof kd_log_buf - l, fmt, ap);
    size_t l2 = strlen(kd_log_buf);
    if (l2 < sizeof kd_log_buf - 1 && kd_log_buf[l2 - 1] != '\n')
        kd_log_buf[l2] = '\n', kd_log_buf[l2 + 1] = 0;
#else
    if (!kd_logf) kd_logf = fopen(KD_LOG, "w");
    if (kd_logf) { vfprintf(kd_logf, fmt, ap); fputc('\n', kd_logf); fflush(kd_logf); }
    else { vfprintf(stderr, fmt, ap); fputc('\n', stderr); }
#endif
    va_end(ap);
}

/* ------------------------------------------------------------------ */
/* the map: same format, same files, same source rules as the hook */

static const struct { const char *name; int code; } kd_names[] = {
    { "enter", KEY_ENTER }, { "ok", KEY_ENTER },
    { "return", KEY_BACK }, { "back", KEY_BACK },
    { "menu", KEY_MENU },
    { "prev", KEY_UP }, { "prew", KEY_UP }, { "up", KEY_UP },
    { "next", KEY_DOWN }, { "down", KEY_DOWN },
    { "power", KEY_POWER },
    { "none", -1 },
};

static int kd_map[KEY_MAX + 1];       /* 0 identity, -1 disabled, else new code */
static int kd_n;                      /* non-identity entries */
static int kd_src = -1;               /* -1 fresh, 0 stock-by-card, 1 SD, 2 internal */
static time_t kd_sd_mtime = -1;
static off_t  kd_sd_size = -1;
static struct timespec kd_last;

static const char *kd_name(int code)
{
    for (unsigned i = 0; i < sizeof kd_names / sizeof kd_names[0]; i++)
        if (kd_names[i].code == code) return kd_names[i].name;
    return "?";
}

static int kd_lookup(const char *s)
{
    for (unsigned i = 0; i < sizeof kd_names / sizeof kd_names[0]; i++)
        if (!strcasecmp(s, kd_names[i].name)) return kd_names[i].code;   /* "none" is -1 */
    char *e;
    long v = strtol(s, &e, 10);
    return (*s && !*e && v > 0 && v <= KEY_MAX) ? (int)v : 0;
}

/*
 * Parse "button = action" text into kd_map.  Returns >= 0 (entries) on
 * success, -1 when the file is REFUSED whole (lockout).  Hardening the
 * hook does not have: overlong lines and 3+-token lines are rejected
 * with a log line; a map that disables BOTH enter and return is a
 * lockout - refused, caller keeps the previous map and must NOT save
 * the internal copy.
 */
static int kd_parse(const char *txt)
{
    int newmap[KEY_MAX + 1];
    memset(newmap, 0, sizeof newmap);
    int n = 0, lno = 0;
    const char *p = txt;
    while (*p) {
        char line[KD_LINE_MAX], a[32], b[32];
        size_t l = strcspn(p, "\r\n");
        if (l >= sizeof line) {                       /* NOT truncated into a bad parse */
            kd_log("keymap: line %d ignored (longer than %d)", lno + 1, (int)sizeof line - 1);
            while (*p && *p != '\r' && *p != '\n') p++;
            while (*p == '\r' || *p == '\n') p++;
            lno++;
            continue;
        }
        snprintf(line, sizeof line, "%.*s", (int)l, p);
        p += l; while (*p == '\r' || *p == '\n') p++;
        lno++;
        char *h = strchr(line, '#'); if (h) *h = 0;
        for (char *c = line; *c; c++) if (*c == '=' || *c == ':') *c = ' ';
        char junk[8];
        int ntok = sscanf(line, "%31s %31s %7s", a, b, junk);
        if (ntok <= 0) continue;                       /* blank or comment-only */
        if (ntok == 1) { kd_log("keymap: line %d ignored (no action for '%s')", lno, a); continue; }
        if (ntok >= 3) { kd_log("keymap: line %d ignored (extra token '%s')", lno, junk); continue; }
        int from = kd_lookup(a), to = kd_lookup(b);
        if (from <= 0 || !to) { kd_log("keymap: line %d ignored (unknown '%s' or '%s')", lno, a, b); continue; }
        if (to == from) continue;
        newmap[from] = to; n++;
    }
    if (newmap[KEY_ENTER] < 0 && newmap[KEY_BACK] < 0) {
        kd_log("keymap: REFUSED - the map disables both enter and return");
        return -1;
    }
    memcpy(kd_map, newmap, sizeof kd_map);
    return n;
}

static void kd_log_map(const char *src)
{
    char s[512] = "";
    for (int k = 1; k <= KEY_MAX; k++) {
        if (!kd_map[k]) continue;
        size_t l = strlen(s);
        if (l + 64 > sizeof s) break;
        int known = 0;
        for (unsigned i = 0; i < sizeof kd_names / sizeof kd_names[0]; i++)
            if (kd_names[i].code == k && kd_names[i].code > 0) known = 1;
        snprintf(s + l, sizeof s - l, "%s%s->%s", l ? ", " : "",
                 known ? kd_name(k) : "?",
                 kd_map[k] < 0 ? "none" : kd_name(kd_map[k]));
    }
    kd_log("keymap: %s: %s", src, kd_n ? s : "stock layout");
}

static char *kd_slurp(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    char *b = malloc(4096);
    ssize_t r = b ? read(fd, b, 4095) : -1;
    close(fd);
    if (r < 0) { free(b); return NULL; }
    b[r] = 0;
    return b;
}

static int kd_sd_mounted(void)
{
#ifdef KEYMAPD_TEST
    const char *mk = getenv("KM_TEST_SD_FILE");
    if (mk && *mk) { struct stat st; return stat(mk, &st) == 0; }
    return 0;
#else
    struct stat a, b;
    return stat("/mnt/sd_0", &a) == 0 && stat("/mnt", &b) == 0 && a.st_dev != b.st_dev;
#endif
}

/* the hook's km_refresh semantics, verbatim: SD is the source of truth
 * while a card is mounted (mtime+size dedup), a mounted card without
 * the file resets to stock AND unlinks the internal copy, no card ->
 * the internal copy, once. */
static void kd_refresh(int force)
{
    struct timespec now;
    kd_now(&now);
    if (!force && now.tv_sec - kd_last.tv_sec < KD_REFRESH_S) return;
    kd_last = now;
    if (kd_sd_mounted()) {
        struct stat st;
        if (stat(KM_SD, &st) != 0) {
            if (kd_src != 0 || kd_n) {
                memset(kd_map, 0, sizeof kd_map); kd_n = 0; kd_src = 0;
                unlink(KM_INT);
                kd_log_map("no " KM_SD);
            }
            kd_sd_mtime = -1; kd_sd_size = -1;
            return;
        }
        /* 207: the dedup is mtime+size ONLY - it
         * previously required kd_src == 1, so a REFUSED map (which never
         * latches src 1) was re-slurped and re-refused on every refresh
         * until the file changed; mtime/size latch BEFORE the parse. */
        if (st.st_mtime == kd_sd_mtime && st.st_size == kd_sd_size) return;
        char *t = kd_slurp(KM_SD);
        if (!t) return;
        kd_sd_mtime = st.st_mtime; kd_sd_size = st.st_size;
        int n = kd_parse(t);
        if (n < 0) { free(t); return; }               /* refused: keep the current map */
        kd_n = n; kd_src = 1;
        FILE *f = fopen(KM_INT ".tmp", "w");          /* the internal copy for card-less boots */
        if (f) { fputs(t, f); if (fclose(f) == 0) rename(KM_INT ".tmp", KM_INT); }
        free(t);
        kd_log_map(KM_SD);
    } else if (kd_src < 0) {
        char *t = kd_slurp(KM_INT);
        kd_src = 2;
        if (t) {
            int n = kd_parse(t);
            if (n >= 0) { kd_n = n; kd_log_map(KM_INT " (no SD card yet)"); }
            else kd_log("keymap: internal copy refused (lockout)");  /* stays stock */
        } else {
            kd_n = 0;
            kd_log("keymap: no card, no saved keymap");
            kd_log_map("boot");
        }
        free(t);
    }
}

/* ------------------------------------------------------------------ */
/* the daemon */

static volatile sig_atomic_t kd_stop;

#ifdef KEYMAPD_TEST
/* scenario isolation: the battery resets the static map state */
void kd_test_reset(void);
void kd_test_reset(void)
{
    memset(kd_map, 0, sizeof kd_map);
    kd_n = 0; kd_src = -1; kd_sd_mtime = -1; kd_sd_size = -1;
    kd_last.tv_sec = 0; kd_last.tv_nsec = 0;
    kd_stop = 0;
}
#endif

static void kd_sighandler(int sig)
{
    (void)sig;
    kd_stop = 1;
}

static int kd_mark_fd = -1;              /* held for the daemon's lifetime (the flock) */

/* 207 (the pair flip's passivity seam, report §33.6): the marker is not a
 * presence flag - it is a LIVE-HELD exclusive flock.  The hook probes it
 * non-blocking (km_daemon_check in keymap.inc): EWOULDBLOCK = the daemon
 * owns the pipeline, an acquirable lock = a stale file from a crashed
 * predecessor (or no daemon at all).  The lock releases with this fd no
 * matter HOW the process dies; unlinking on the clean exit removes even
 * the stale shell. */
static void kd_mark(void)
{
    kd_mark_fd = open(KD_MARKER, O_CREAT | O_RDWR, 0644);
    if (kd_mark_fd < 0) return;
    if (flock(kd_mark_fd, LOCK_EX | LOCK_NB) != 0) {
        /* somebody holds it: a predecessor instance owns the pipeline -
         * leave the marker alone (the failed grab below ends this run
         * without touching the stock pipeline). */
        close(kd_mark_fd);
        kd_mark_fd = -1;
        return;
    }
    if (ftruncate(kd_mark_fd, 0) == 0) {
        char b[32];
        int n = snprintf(b, sizeof b, "%d\n", (int)getpid());
        if (n > 0) {
            ssize_t wr = write(kd_mark_fd, b, (size_t)n);
            (void)wr;                     /* the pid line is informational, never fatal */
        }
    }
}

static void kd_unmark(void)
{
    /* 207: unlink ONLY when WE hold the flock -
     * kd_mark can lose the race to a live predecessor (kd_mark_fd == -1,
     * the predecessor owns the marker), and an unconditional unlink would
     * delete the LIVE owner's marker: the hook's probe would then see no
     * daemon and translate the predecessor's already-translated virtual
     * stream.  A loser never touches the winner's marker. */
    if (kd_mark_fd >= 0) {
        unlink(KD_MARKER);                /* the stale shell goes too */
        close(kd_mark_fd);
        kd_mark_fd = -1;
    }
}

/* returns 0 on a clean (signal) exit, non-zero on fatal errors */
int kd_main(void)
{
    kd_log("keymapd " KD_VERSION ": starting");

    if (kd_player_running()) {                        /* a post-boot restart would re-grab
                                                        * a device the player already owns */
        kd_log("keymapd: hiby_player is already running - exiting (start it before the player)");
        return 4;
    }
    kd_refresh(1);                                     /* the boot-time map (SD or internal) */

    int rfd = kd_open_real();
    if (rfd < 0) {
        kd_log("keymapd: no " KD_NAME " device - exiting");
        return 1;                                      /* nothing touched */
    }
    int ufd = kd_uinput_create(KD_NAME);               /* the virtual device FIRST */
    if (ufd < 0) {
        kd_log("keymapd: uinput unavailable - exiting");
        close(rfd);
        return 2;                                      /* stock pipeline untouched */
    }
    if (kd_grab(rfd) < 0) {
        kd_log("keymapd: EVIOCGRAB failed - exiting");
        close(ufd);                                    /* destroys the virtual device */
        close(rfd);
        return 3;
    }
    kd_mark();
    kd_log("keymapd: pipeline owned (real fd %d, virtual fd created, grabbed)", rfd);

    struct sigaction sa = { 0 };
    sa.sa_handler = kd_sighandler;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    struct input_event ev;
    int rc = 0;
    while (!kd_stop) {
        int r = kd_poll(rfd, KD_POLL_MS);
        if (r == 0) { kd_refresh(0); continue; }       /* poll-timeout reload path */
#ifdef KEYMAPD_TEST
        if (r == -2) break;                           /* the fixture ends the scenario */
#endif
        if (r < 0) { kd_log("keymapd: poll failed - exiting"); rc = 5; break; }
        if (kd_read_event(rfd, &ev) != 0) {
            kd_log("keymapd: read failed/EOF - exiting");
            rc = 6;
            break;
        }
        kd_refresh(0);                                 /* press-time reload, like the hook */
        if (ev.type == EV_KEY && ev.code <= KEY_MAX && kd_map[ev.code]) {
            if (kd_map[ev.code] < 0) continue;         /* "none": drop, no EV_SYN rewrite */
            ev.code = (unsigned short)kd_map[ev.code];
        }
        if (kd_emit(ufd, &ev) < 0) {
            kd_log("keymapd: emit failed - exiting");
            rc = 7;
            break;
        }
    }

    kd_unmark();
    kd_release(rfd);
    close(ufd);
    close(rfd);
    kd_log("keymapd: stopped (%s)", rc ? "fatal" : "signal");
    return rc;
}

#ifndef KEYMAPD_TEST
int main(void)
{
    return kd_main();
}
#endif
