/*
 * Button remapping (included by libdpsmod.c)
 *
 * The player reads the front buttons as Linux input events from the
 * "gpio-keys" device (/dev/input/eventN, scanned by name).  read() is wrapped:
 * on that device only, EV_KEY codes are translated through km_map[]; every other
 * read (audio files, ALSA, sockets) passes straight through.  No player code is
 * patched, so this is independent of the mode bits.
 *
 * Buttons (kernel gpio-keys table of the stock V1.3 kernel):
 *   enter  (ok)    28 KEY_ENTER      prev (up, "PREW")  103 KEY_UP
 *   return (back) 158 KEY_BACK       next (down)        108 KEY_DOWN
 *   menu          139 KEY_MENU       power              116 KEY_POWER
 * The play/pause button is a separate codec-driver device and is not remapped.
 *
 * Config: SD card  .dpsmod/keymap.txt   ("button = action" lines, see
 * keymap-example.txt).  The SD file is the source of truth whenever a card is
 * mounted: it is copied to /data/.dpsmod/keymap.txt (used while no card is in,
 * e.g. at boot before the card is mounted); a mounted card WITHOUT keymap.txt
 * resets to the stock layout.  Re-checked at most every 2 s, on a button press.
 * (build 206: the dirs moved - SD <SD>/dpsmod -> <SD>/.dpsmod, internal
 * /data/mod -> /data/.dpsmod; S92 migrates both on the first 206 boot.)
 */
#include <dlfcn.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/sysmacros.h>
#include <fcntl.h>
#include <ctype.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <linux/input.h>

#ifndef MODDIR
#define MODDIR "/data/.dpsmod"     /* standalone include (libdpsmod_trace.c defines its own) */
#endif
#ifndef KM_SD
#define KM_SD    "/mnt/sd_0/.dpsmod/keymap.txt"
#endif
#ifndef KM_INT
#define KM_INT   MODDIR "/keymap.txt"
#endif
#define KM_FDS   1024

static const struct { const char *name; int code; } km_names[] = {
    { "enter", KEY_ENTER }, { "ok", KEY_ENTER },
    { "return", KEY_BACK }, { "back", KEY_BACK },
    { "menu", KEY_MENU },
    { "prev", KEY_UP }, { "prew", KEY_UP }, { "up", KEY_UP },
    { "next", KEY_DOWN }, { "down", KEY_DOWN },
    { "power", KEY_POWER },
    { "none", -1 },
};
static const int km_keys[] = { KEY_ENTER, KEY_BACK, KEY_MENU, KEY_UP, KEY_DOWN, KEY_POWER };

static int km_on;                          /* set in the player only */
static int km_map[KEY_MAX + 1];            /* 0 = unchanged, -1 = disabled, else new code */
static int km_n;                           /* active (non-identity) entries */
static signed char km_fd[KM_FDS];          /* 0 unknown, 1 gpio-keys, -1 other */
static time_t km_sd_mtime = -1;
static off_t km_sd_size = -1;
static int km_src = -1;                    /* 0 none, 1 SD, 2 internal copy */
static struct timespec km_last;
static pthread_mutex_t km_mx = PTHREAD_MUTEX_INITIALIZER;
static ssize_t (*real_read)(int, void *, size_t);
static int (*real_close)(int);

static const char *km_name(int code)
{
    for (unsigned i = 0; i < N(km_names); i++) if (km_names[i].code == code) return km_names[i].name;
    return "?";
}

static int km_lookup(const char *s)
{
    for (unsigned i = 0; i < N(km_names); i++) if (!strcasecmp(s, km_names[i].name)) return km_names[i].code;
    char *e;
    long v = strtol(s, &e, 10);                       /* raw key codes are accepted too */
    return (*s && !*e && v > 0 && v <= KEY_MAX) ? (int)v : 0;
}

/* parse "button = action" text into km_map; returns entries */
static int km_parse(const char *txt)
{
    memset(km_map, 0, sizeof km_map);
    int n = 0, lno = 0;
    const char *p = txt;
    while (*p) {
        char line[128], a[32], b[32];
        size_t l = strcspn(p, "\r\n");
        snprintf(line, sizeof line, "%.*s", (int)(l < sizeof line - 1 ? l : sizeof line - 1), p);
        p += l; while (*p == '\r' || *p == '\n') p++;
        lno++;
        char *h = strchr(line, '#'); if (h) *h = 0;
        for (char *c = line; *c; c++) if (*c == '=' || *c == ':') *c = ' ';
        if (sscanf(line, "%31s %31s", a, b) != 2) continue;
        int from = km_lookup(a), to = km_lookup(b);
        if (from <= 0 || !to) { L("keymap: line %d ignored (unknown button '%s' or '%s')", lno, a, b); continue; }
        if (to == from) continue;
        km_map[from] = to; n++;
    }
    return n;
}

static void km_log(const char *src)
{
    char s[256] = "";
    for (unsigned i = 0; i < N(km_keys); i++) {
        int k = km_keys[i], t = km_map[k];
        if (!t) continue;
        size_t l = strlen(s);
        snprintf(s + l, sizeof s - l, "%s%s->%s", l ? ", " : "", km_name(k), t < 0 ? "none" : km_name(t));
    }
    for (int k = 1; k <= KEY_MAX; k++) {                 /* raw codes outside the 6 buttons */
        int known = 0;
        for (unsigned i = 0; i < N(km_keys); i++) known |= km_keys[i] == k;
        if (!known && km_map[k]) { size_t l = strlen(s); snprintf(s + l, sizeof s - l, "%s%d->%d", l ? ", " : "", k, km_map[k]); }
    }
    L("keymap: %s: %s", src, km_n ? s : "stock layout");
}

static char *km_slurp(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    char *b = malloc(4096);
    ssize_t r = b ? real_read(fd, b, 4095) : -1;
    real_close(fd);
    if (r < 0) { free(b); return NULL; }
    b[r] = 0;
    return b;
}

static int km_sd_mounted(void)
{
#ifdef KM_TEST
    {   /* host/qemu tests: a marker file stands in for the SD mount (the
         * production predicate needs a distinct st_dev under /mnt, which a
         * test sandbox cannot mount) - the scrobbler's SCROBBLED_TEST_SD_FILE
         * seam pattern.  Production defines no KM_TEST: preprocessed source
         * unchanged. */
        const char *mk = getenv("KM_TEST_SD_FILE");
        if (mk && *mk) { struct stat st; return stat(mk, &st) == 0; }
    }
#endif
    struct stat a, b;
    return stat("/mnt/sd_0", &a) == 0 && stat("/mnt", &b) == 0 && a.st_dev != b.st_dev;
}

static void km_refresh(int force)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (!force && now.tv_sec - km_last.tv_sec < 2) return;
    km_last = now;
    if (km_sd_mounted()) {
        struct stat st;
        if (stat(KM_SD, &st) != 0) {
            if (km_src != 0 || km_n) {
                memset(km_map, 0, sizeof km_map); km_n = 0; km_src = 0;
                unlink(KM_INT);
                km_log("no " KM_SD);
            }
            km_sd_mtime = -1; km_sd_size = -1;
            return;
        }
        if (km_src == 1 && st.st_mtime == km_sd_mtime && st.st_size == km_sd_size) return;
        char *t = km_slurp(KM_SD);
        if (!t) return;
        km_sd_mtime = st.st_mtime; km_sd_size = st.st_size;
        km_n = km_parse(t); km_src = 1;
        FILE *f = fopen(KM_INT ".tmp", "w");            /* keep a copy for card-less boots */
        if (f) { fputs(t, f); if (fclose(f) == 0) rename(KM_INT ".tmp", KM_INT); }
        free(t);
        km_log(KM_SD);
    } else if (km_src < 0) {                              /* no card (yet): internal copy, once */
        char *t = km_slurp(KM_INT);
        km_src = 2;
        km_n = t ? km_parse(t) : 0;
        km_log(t ? KM_INT " (no SD card yet)" : "no card, no saved keymap");
        free(t);
    }
}

/* is fd the gpio-keys input device?  (re-verified for cached hits: fds get reused) */
static int km_is_keys(int fd)
{
#ifdef KM_TEST
    if (fd >= 0 && fd < KM_FDS && km_fd[fd] == 1) return 1;   /* pre-seeded by the test: no char device exists under qemu */
#endif
    if (fd < 0 || fd >= KM_FDS || km_fd[fd] < 0) return 0;
    struct stat st;
    if (fstat(fd, &st) || !S_ISCHR(st.st_mode) || major(st.st_rdev) != 13) { km_fd[fd] = -1; return 0; }
    if (km_fd[fd] == 1) return 1;
    char name[64] = "";
    if (ioctl(fd, EVIOCGNAME(sizeof name - 1), name) < 0) name[0] = 0;
    km_fd[fd] = strcmp(name, "gpio-keys") ? -1 : 1;
    if (km_fd[fd] == 1) L("keymap: fd %d is the gpio-keys button device", fd);
    return km_fd[fd] == 1;
}

static void km_resolve(void)
{
    if (!real_read) real_read = (ssize_t (*)(int, void *, size_t))dlsym(RTLD_NEXT, "read");
    if (!real_close) real_close = (int (*)(int))dlsym(RTLD_NEXT, "close");
}

ssize_t read(int fd, void *buf, size_t n)
{
    if (!real_read) { km_resolve(); if (!real_read) return syscall(SYS_read, fd, buf, n); }
    ssize_t r = real_read(fd, buf, n);
    if (!km_on || r < (ssize_t)sizeof(struct input_event) || r % sizeof(struct input_event)) return r;
    if (fd >= 0 && fd < KM_FDS && km_fd[fd] < 0) return r;            /* fast path: known non-input */
    pthread_mutex_lock(&km_mx);
    if (km_is_keys(fd)) {
        km_refresh(0);
        struct input_event *ev = buf;
        for (ssize_t i = 0; i < r / (ssize_t)sizeof *ev; i++) {
            if (ev[i].type == EV_KEY) {           /* dps-l2-rea v11.14: the raw input trace -
                                                      correlate with the sel tracker and the
                                                      dispatch logs to draw the routing gap */
                L("v11.14: KEY %d (%s) v%d", ev[i].code,
                  ev[i].code == KEY_ENTER ? "enter" :
                  ev[i].code == KEY_BACK  ? "return" :
                  ev[i].code == KEY_MENU  ? "menu" :
                  ev[i].code == KEY_UP    ? "prev" :
                  ev[i].code == KEY_DOWN  ? "next" : "?",
                  ev[i].value);
            }
            if (ev[i].type == EV_KEY && ev[i].code <= KEY_MAX && km_map[ev[i].code]) {
                if (km_map[ev[i].code] < 0) { ev[i].type = EV_SYN; ev[i].code = SYN_REPORT; ev[i].value = 0; }
                else ev[i].code = (unsigned short)km_map[ev[i].code];
            }
            /* dps-l2-rea v11.16: the LV +0x8c pass-through is delivered BOTH
               the press and the release of every key (proven in the v11.15
               log) - it must act on ENTER presses only.  Record the
               app-facing (post-remap) ENTER state here, in the same input
               thread, a moment before the framework translates and
               delivers the event. */
            if (ev[i].type == EV_KEY && ev[i].code == KEY_ENTER)
                tr_enter_down = ev[i].value > 0;
        }
    }
    pthread_mutex_unlock(&km_mx);
    return r;
}

int close(int fd)
{
    if (!real_close) { km_resolve(); if (!real_close) return syscall(SYS_close, fd); }
    if (fd >= 0 && fd < KM_FDS) km_fd[fd] = 0;
    return real_close(fd);
}

static void km_init(void)
{
    km_resolve();
    km_on = real_read && real_close;
    if (!km_on) { L("keymap: dlsym failed - remapping off"); return; }
    pthread_mutex_lock(&km_mx);
    km_refresh(1);
    pthread_mutex_unlock(&km_mx);
}
