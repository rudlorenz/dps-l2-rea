/* keymapd_test.c — build 207 Phase 6 (report §33.6): the host battery for
 * the keymap daemon.  keymapd.c is compiled with -DKEYMAPD_TEST: the
 * kernel device layer is REPLACED by this driver's fixtures (an
 * injectable real-device event stream with mid-stream MUTATION
 * MARKERS, a recorded virtual-device emit log, scripted failures, a
 * fake clock for the 2 s throttle), while ALL of the daemon's real
 * logic - the map files' source-of-truth rules, the parser hardening,
 * the lockout refusal, the create-before-grab startup ordering, the
 * pump/translate/drop loop - runs for real, ONE kd_main() per
 * scenario.
 *
 * The mutation markers matter: the dedup/throttle/lockout semantics
 * only exist WITHIN a run (each boot force-parses the map), so the
 * battery rewrites the map files BETWEEN queued events (a marker fires
 * a declarative mutation: set the fake clock, rewrite/unlink the SD or
 * internal file, keep-or-bump its mtime) and asserts the daemon's
 * mid-run behavior, not a fresh boot's.
 *
 * The KM_SD/KM_INT/KD_LOG/KD_MARKER paths are -D-overridden into the
 * work dir (argv[1]); the SD mount is a marker file (KM_TEST_SD_FILE,
 * the scrobbler seam pattern).  The same battery binary is also built
 * static for mipsel (zig) and run under qemu-mipsel by the wall - the
 * target-arch input_event layout is compile-asserted in keymapd.c.
 *
 * build:  cc -O1 -DKEYMAPD_TEST \
 *             -DKM_SD='"$W/sdkeymap.txt"' -DKM_INT='"$W/intkeymap.txt"' \
 *             -DKD_LOG='"$W/keymapd.log"' -DKD_MARKER='"$W/keymapd.on"' \
 *             dps-l2/mod/keymapd/keymapd.c tests/keymapd_test.c -o keymapd_test
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <sys/file.h>
#include <signal.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#include <linux/input.h>

/* keymapd's seamed surface */
extern char kd_log_buf[8192];
extern int kd_main(void);
extern void kd_test_reset(void);

/* ------------------------------------------------------------------ */
/* the fixture device layer */

#define KMD_MARKER_TYPE 0xFFFF              /* a queue marker: not an event */

static struct input_event fq[256];        /* the real device's event stream */
static int fq_n, fq_i;
static struct input_event emitted[512];  /* everything written to the virtual device */
static int emit_n;
static char order[512];                  /* device-call order log */
static int fail_open_real, fail_uinput, fail_grab, fail_read, fail_poll, fail_emit;
static int grabs, releases;
static long long fake_time = 1000;       /* fake CLOCK_MONOTONIC, seconds */
static int player_running;
static int poll_timeouts = 64;            /* idle polls before the scenario ends */
static int idle_sleep_us;                 /* scenario 14: real idling for the flock probe
                                           * (0 everywhere else: the tests are instant) */

/* the declarative mid-stream mutations (applied by marker id) */
static char sd_path[512], int_path[512], log_path[512], marker_path[512], mount_path[512];

struct mut {
    int id;
    long long t;            /* set the fake clock (0: keep) */
    const char *sd;         /* rewrite the SD file, mtime = fake_time+10 */
    const char *sd_same;    /* rewrite the SD file KEEPING mtime+size (dedup proof) */
    const char *intxt;      /* rewrite the internal copy */
    int del_sd, del_int;
};
static struct mut muts[16];
static int mut_n;

static void apply_mut(int id)
{
    for (int i = 0; i < mut_n; i++) {
        if (muts[i].id != id) continue;
        if (muts[i].t) fake_time = muts[i].t;
        if (muts[i].sd) {
            FILE *f = fopen(sd_path, "w");
            if (f) { fputs(muts[i].sd, f); fclose(f); }
            struct timeval tv = { fake_time + 10, 0 };
            utimes(sd_path, (const struct timeval[]){ tv, tv });
        }
        if (muts[i].sd_same) {
            struct stat st; stat(sd_path, &st);            /* the CURRENT stats */
            FILE *f = fopen(sd_path, "w");
            if (f) { fputs(muts[i].sd_same, f); fclose(f); }
            struct timeval tv = { st.st_mtime, 0 };
            utimes(sd_path, (const struct timeval[]){ tv, tv });
        }
        if (muts[i].intxt) {
            FILE *f = fopen(int_path, "w");
            if (f) { fputs(muts[i].intxt, f); fclose(f); }
        }
        if (muts[i].del_sd) unlink(sd_path);
        if (muts[i].del_int) unlink(int_path);
    }
}

static void ord(const char *s)
{
    size_t l = strlen(order);
    snprintf(order + l, sizeof order - l, "%s%s", l ? "," : "", s);
}

int kd_open_real(void)
{
    ord("open");
    return fail_open_real ? -1 : 10;
}

int kd_uinput_create(const char *name)
{
    (void)name;
    ord("uinput");
    return fail_uinput ? -1 : 11;
}

int kd_grab(int fd)
{
    (void)fd;
    ord("grab");
    if (fail_grab) return -1;
    grabs++;
    return 0;
}

void kd_release(int fd)
{
    (void)fd;
    ord("release");
    releases++;
}

int kd_read_event(int fd, struct input_event *ev)
{
    (void)fd;
    if (fail_read) return -1;
    while (fq_i < fq_n) {
        if (fq[fq_i].type == KMD_MARKER_TYPE) {
            apply_mut(fq[fq_i].value);
            fq_i++;
            continue;
        }
        *ev = fq[fq_i++];
        return 0;
    }
    return 1;                              /* EOF: scenario queue drained */
}

int kd_emit(int ufd, const struct input_event *ev)
{
    (void)ufd;
    if (fail_emit) return -1;
    if (emit_n < (int)(sizeof emitted / sizeof emitted[0])) emitted[emit_n++] = *ev;
    return 0;
}

int kd_poll(int fd, int timeout_ms)
{
    (void)fd; (void)timeout_ms;
    if (fail_poll) return -1;
    if (fq_i < fq_n) return 1;            /* pending events drain first */
    if (poll_timeouts-- > 0) {
        if (idle_sleep_us) usleep((useconds_t)idle_sleep_us);
        return 0;                         /* idle window: the poll-timeout reload path */
    }
    return -2;                            /* the scenario ends */
}

void kd_now(struct timespec *ts)
{
    ts->tv_sec = (time_t)fake_time;
    ts->tv_nsec = 0;
}

int kd_player_running(void)
{
    return player_running;
}

/* ------------------------------------------------------------------ */
/* scenario helpers */

static int n_fail;
#define CHECK(cond, msg) do { \
        if (cond) { printf("  ok   %s\n", msg); } \
        else { printf("  FAIL %s\n", msg); n_fail++; } \
    } while (0)

static const char *work;

static void files_reset(void)
{
    char tmp[600];
    unlink(sd_path); unlink(int_path);
    snprintf(tmp, sizeof tmp, "%s.tmp", int_path); unlink(tmp);
    unlink(log_path); unlink(marker_path); unlink(mount_path);
}

static void fixture_reset(void)
{
    kd_test_reset();
    files_reset();
    fq_n = fq_i = 0;
    emit_n = 0;
    order[0] = 0;
    fail_open_real = fail_uinput = fail_grab = fail_read = fail_poll = fail_emit = 0;
    grabs = releases = 0;
    fake_time = 1000;
    player_running = 0;
    poll_timeouts = 64;
    mut_n = 0;
    kd_log_buf[0] = 0;
}

static void ev(int type, int code, int value)
{
    memset(&fq[fq_n], 0, sizeof fq[fq_n]);
    fq[fq_n].type = (unsigned short)type;
    fq[fq_n].code = (unsigned short)code;
    fq[fq_n].value = value;
    fq_n++;
}

static void mark(int id) { ev(KMD_MARKER_TYPE, 0, id); }

static void ev_press(int code)   { ev(EV_KEY, code, 1); ev(EV_SYN, SYN_REPORT, 0); }
static void ev_release(int code) { ev(EV_KEY, code, 0); ev(EV_SYN, SYN_REPORT, 0); }
static void ev_hold(int code)    { ev(EV_KEY, code, 2); ev(EV_SYN, SYN_REPORT, 0); }

static void mut(int id, long long t, const char *sd, const char *sd_same,
                const char *intxt, int del_sd, int del_int)
{
    muts[mut_n].id = id; muts[mut_n].t = t; muts[mut_n].sd = sd;
    muts[mut_n].sd_same = sd_same; muts[mut_n].intxt = intxt;
    muts[mut_n].del_sd = del_sd; muts[mut_n].del_int = del_int;
    mut_n++;
}

static int emits_at(int i, int type, int code, int value)
{
    return i < emit_n && emitted[i].type == type && emitted[i].code == code &&
           emitted[i].value == value;
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (f) { fputs(text, f); fclose(f); }
}

/* the boot-time SD file: written with the scenario's fake mtime */
static void put_sd(const char *text)
{
    put(sd_path, text);
    struct timeval tv = { fake_time + 10, 0 };
    utimes(sd_path, (const struct timeval[]){ tv, tv });
}

static void card_in(void)   { put(mount_path, "mounted"); }
static void card_out(void) { unlink(mount_path); }

static int file_is(const char *path, const char *want)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char b[4096] = "";
    size_t r = fread(b, 1, sizeof b - 1, f);
    fclose(f);
    b[r] = 0;
    return !strcmp(b, want);
}

static int has_log(const char *needle)
{
    return !!strstr(kd_log_buf, needle);
}

/* 207: scenario 15 counts REFUSED lines - the
 * refused-file dedup proof (a re-slurp re-logs the refusal). */
static int count_log(const char *needle)
{
    int n = 0;
    const char *p = kd_log_buf;
    while ((p = strstr(p, needle)) != NULL) { n++; p += strlen(needle); }
    return n;
}

/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    if (argc > 1) work = argv[1]; else work = ".";
    snprintf(sd_path, sizeof sd_path, "%s/sdkeymap.txt", work);
    snprintf(int_path, sizeof int_path, "%s/intkeymap.txt", work);
    snprintf(log_path, sizeof log_path, "%s/keymapd.log", work);
    snprintf(marker_path, sizeof marker_path, "%s/keymapd.on", work);
    snprintf(mount_path, sizeof mount_path, "%s/sd_mounted", work);
    char mkenv[700];
    snprintf(mkenv, sizeof mkenv, "KM_TEST_SD_FILE=%s", mount_path);
    putenv(mkenv);

    printf("== 1. clean boot: identity pass-through, stock pipeline order\n");
    fixture_reset();
    card_out();
    ev_press(KEY_ENTER); ev_release(KEY_ENTER);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(!strcmp(order, "open,uinput,grab,release"),
          "order: open -> uinput -> grab (create BEFORE grab), release at exit");
    CHECK(emits_at(0, EV_KEY, KEY_ENTER, 1) && emits_at(1, EV_SYN, SYN_REPORT, 0) &&
          emits_at(2, EV_KEY, KEY_ENTER, 0) && emits_at(3, EV_SYN, SYN_REPORT, 0) && emit_n == 4,
          "unmapped keys forwarded verbatim (press, SYN, release, SYN)");
    CHECK(has_log("stock layout"), "boot logs the stock layout");

    printf("== 2. SD map: translation, hold, and the internal copy\n");
    fixture_reset();
    card_in();
    put_sd("enter = power\nmenu = next\n");
    ev_press(KEY_ENTER); ev_hold(KEY_ENTER); ev_release(KEY_ENTER);
    ev_press(KEY_MENU); ev_release(KEY_MENU);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_KEY, KEY_POWER, 1) && emits_at(1, EV_SYN, SYN_REPORT, 0) &&
          emits_at(2, EV_KEY, KEY_POWER, 2) && emits_at(3, EV_SYN, SYN_REPORT, 0) &&
          emits_at(4, EV_KEY, KEY_POWER, 0) && emits_at(5, EV_SYN, SYN_REPORT, 0),
          "enter->power: press, hold (value 2), release all translated");
    CHECK(emits_at(6, EV_KEY, KEY_DOWN, 1) && emits_at(8, EV_KEY, KEY_DOWN, 0) && emit_n == 10,
          "menu->next translated (release too), SYN forwarded");
    CHECK(has_log("enter->power, menu->next"), "map logged");
    CHECK(file_is(int_path, "enter = power\nmenu = next\n"),
          "internal copy saved for card-less boots");

    printf("== 3. 'none' drops the event (no EV_SYN rewrite needed at the daemon)\n");
    fixture_reset();
    card_in();
    put_sd("menu = none\n");
    ev_press(KEY_MENU); ev_release(KEY_MENU);
    ev_press(KEY_ENTER); ev_release(KEY_ENTER);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_SYN, SYN_REPORT, 0) && emits_at(1, EV_SYN, SYN_REPORT, 0) &&
          emits_at(2, EV_KEY, KEY_ENTER, 1) && emits_at(3, EV_SYN, SYN_REPORT, 0) &&
          emits_at(4, EV_KEY, KEY_ENTER, 0) && emits_at(5, EV_SYN, SYN_REPORT, 0) && emit_n == 6,
          "menu press/release dropped, both its SYN pass, enter forwarded");

    printf("== 4. mid-run reload: mtime+size dedup holds, the bumped mtime reloads\n");
    fixture_reset();
    card_in();
    put_sd("enter = power\n");                    /* size 14, mtime 1010 */
    ev_press(KEY_ENTER);                          /* press 1: 'power' */
    mark(1);
    ev_press(KEY_ENTER);                          /* press 2: must still be 'power' */
    mark(2);
    ev_press(KEY_ENTER);                          /* press 3: 'menu' */
    mut(1, 1003, NULL, "enter = menu \n", NULL, 0, 0);   /* same mtime+size: ignored */
    mut(2, 1006, "enter = menu\n", NULL, NULL, 0, 0);    /* bumped mtime: reloaded */
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_KEY, KEY_POWER, 1), "press 1 translated by the boot map");
    CHECK(emits_at(2, EV_KEY, KEY_POWER, 1),
          "press 2: content swapped but mtime+size held -> dedup keeps the old map");
    CHECK(emits_at(4, EV_KEY, KEY_MENU, 1), "press 3: bumped mtime -> new map");

    printf("== 5. the 2 s throttle swallows an immediate recheck\n");
    fixture_reset();
    card_in();
    put_sd("enter = power\n");
    ev_press(KEY_ENTER);
    mark(1);                                      /* new map, inside the throttle window */
    ev_press(KEY_ENTER);
    mark(2);                                      /* only the clock advances */
    ev_press(KEY_ENTER);
    mut(1, 1001, "enter = menu\n", NULL, NULL, 0, 0);
    mut(2, 1005, NULL, NULL, NULL, 0, 0);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_KEY, KEY_POWER, 1) && emits_at(2, EV_KEY, KEY_POWER, 1),
          "press 2 inside the window: the new file is not re-read yet");
    CHECK(emits_at(4, EV_KEY, KEY_MENU, 1), "press 3 after the window: reloaded");

    printf("== 6. card without keymap.txt: reset to stock + internal copy unlinked\n");
    fixture_reset();
    card_in();
    put_sd("enter = power\n");
    ev_press(KEY_ENTER);
    mark(1);                                      /* the SD file disappears */
    ev_press(KEY_ENTER);
    mut(1, 1003, NULL, NULL, NULL, 1, 0);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_KEY, KEY_POWER, 1), "press 1 translated (map loaded at boot)");
    CHECK(emits_at(2, EV_KEY, KEY_ENTER, 1), "press 2 after the file vanished: stock layout");
    CHECK(access(int_path, F_OK) != 0, "internal copy unlinked on the card reset");
    CHECK(has_log("no "), "the reset is logged");
    CHECK(grabs == 1, "the grab survives the reset (no re-grab churn)");

    printf("== 7. card-less boot: the internal copy loads exactly once\n");
    fixture_reset();
    card_out();
    put(int_path, "enter = power\n");
    ev_press(KEY_ENTER);
    mark(1);                                      /* internal copy rewritten mid-run */
    ev_press(KEY_ENTER);
    mut(1, 1004, NULL, NULL, "enter = menu\n", 0, 0);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_KEY, KEY_POWER, 1), "internal copy drives the translation");
    CHECK(emits_at(2, EV_KEY, KEY_POWER, 1),
          "the internal copy is NOT re-read once the card-less source latched");
    CHECK(has_log("(no SD card yet)"), "card-less source logged");

    printf("== 8. lockout: both enter and return disabled -> the whole file is refused\n");
    fixture_reset();
    card_in();
    put_sd("menu = next\n");
    ev_press(KEY_ENTER);
    mark(1);                                      /* the refused map arrives */
    ev_press(KEY_ENTER);
    mut(1, 1003, "enter = none\nreturn = none\n", NULL, NULL, 0, 0);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_KEY, KEY_ENTER, 1), "press 1: enter is stock in the first map");
    CHECK(emits_at(2, EV_KEY, KEY_ENTER, 1),
          "press 2: the refused map never applies - the previous map stays");
    CHECK(file_is(int_path, "menu = next\n"),
          "the internal copy is NOT overwritten with the refused file");
    CHECK(has_log("REFUSED"), "the refusal is logged");

    printf("== 8b. a one-sided 'none' is allowed\n");
    fixture_reset();
    card_in();
    put_sd("enter = none\nmenu = power\n");
    ev_press(KEY_ENTER); ev_press(KEY_MENU);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_SYN, SYN_REPORT, 0) &&
          emits_at(1, EV_KEY, KEY_POWER, 1) && emits_at(2, EV_SYN, SYN_REPORT, 0) &&
          emit_n == 3, "enter dropped, menu->power translated");
    CHECK(!has_log("REFUSED"), "no refusal for a one-sided none");

    printf("== 9. parser hardening: extra tokens, overlong lines, unknown names, raw codes\n");
    fixture_reset();
    card_in();
    put_sd("enter = power junk\nmenu = power\n");
    ev_press(KEY_ENTER); ev_press(KEY_MENU);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_KEY, KEY_ENTER, 1) && emits_at(2, EV_KEY, KEY_POWER, 1),
          "the 3-token line is ignored (enter untouched), menu still translates");
    CHECK(has_log("extra token 'junk'"), "the extra-token rejection is logged");

    fixture_reset();
    card_in();
    {
        char longline[600];
        memset(longline, 'x', sizeof longline - 2);
        longline[sizeof longline - 2] = '\n'; longline[sizeof longline - 1] = 0;
        char buf[700];
        snprintf(buf, sizeof buf, "%s\nenter = power\n", longline);
        put_sd(buf);
    }
    ev_press(KEY_ENTER);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_KEY, KEY_POWER, 1),
          "the overlong line is rejected whole, the next line still parses");
    CHECK(has_log("longer than"), "the overlong rejection is logged");

    fixture_reset();
    card_in();
    put_sd("bogus = power\n28 = 116\n");
    ev_press(KEY_ENTER);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_KEY, KEY_POWER, 1),
          "unknown names ignored; raw codes work (28 = 116 -> enter becomes power)");
    CHECK(has_log("unknown"), "the unknown-name rejection is logged");

    printf("== 10. comments, ':' and '=' interchangeable, identity lines skipped\n");
    fixture_reset();
    card_in();
    put_sd("# a comment\nenter:power\nmenu : menu\n");
    ev_press(KEY_ENTER); ev_press(KEY_MENU);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_KEY, KEY_POWER, 1) && emits_at(2, EV_KEY, KEY_MENU, 1),
          "':' parses, the identity line is a no-op");

    printf("== 11. failure paths: nothing is grabbed before the virtual device exists\n");
    fixture_reset();
    fail_uinput = 1;
    ev_press(KEY_ENTER);
    CHECK(kd_main() == 2, "uinput failure: exit 2");
    CHECK(!strcmp(order, "open,uinput"), "no grab, no release on a uinput failure");
    CHECK(access(marker_path, F_OK) != 0, "no marker left behind");

    fixture_reset();
    fail_grab = 1;
    ev_press(KEY_ENTER);
    CHECK(kd_main() == 3, "grab failure: exit 3");
    CHECK(!strcmp(order, "open,uinput,grab"), "the failed grab is the last device call");
    CHECK(access(marker_path, F_OK) != 0, "no marker without the grab");

    fixture_reset();
    fail_open_real = 1;
    CHECK(kd_main() == 1, "no gpio-keys device: exit 1");
    CHECK(!strcmp(order, "open"), "nothing else touched");

    fixture_reset();
    player_running = 1;
    CHECK(kd_main() == 4, "player already running: exit 4");
    CHECK(order[0] == 0, "the guard exits before ANY device call");
    CHECK(has_log("already running"), "the guard is logged");

    fixture_reset();
    fail_emit = 1;
    ev_press(KEY_ENTER);
    CHECK(kd_main() == 7, "emit failure: exit 7");

    fixture_reset();
    fail_read = 1;
    ev_press(KEY_ENTER);
    CHECK(kd_main() == 6, "read failure: exit 6");

    fixture_reset();
    fail_poll = 1;
    CHECK(kd_main() == 5, "poll failure: exit 5");

    printf("== 12. clean shutdown releases the grab and removes the marker\n");
    fixture_reset();
    card_in();
    put_sd("enter = power\n");
    ev_press(KEY_ENTER);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(grabs == 1 && releases == 1, "the grab is released exactly once");
    CHECK(access(marker_path, F_OK) != 0, "marker removed on the clean exit");
    CHECK(has_log("stopped (signal)"), "the clean-stop path is logged");

    printf("== 13. non-key events pass verbatim (incl. out-of-map codes)\n");
    fixture_reset();
    card_in();
    put_sd("enter = power\n");
    ev(EV_MSC, 4, 12345);
    ev(EV_SYN, SYN_REPORT, 0);
    ev(EV_KEY, KEY_MAX + 1, 1);          /* out-of-map code: forwarded, never translated */
    ev(EV_SYN, SYN_REPORT, 0);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(emits_at(0, EV_MSC, 4, 12345) && emits_at(1, EV_SYN, SYN_REPORT, 0) &&
          emits_at(2, EV_KEY, KEY_MAX + 1, 1) && emits_at(3, EV_SYN, SYN_REPORT, 0) &&
          emit_n == 4, "MSC, out-of-range key codes and SYN forwarded untouched");

    printf("== 14. the marker is a LIVE-HELD flock (the 207 hook passivity seam)\n");
    /* the read() hook probes this lock non-blocking: EWOULDBLOCK = the
     * daemon owns the pipeline (the hook stays passive), acquirable = a
     * stale/crashed daemon's leftover file.  A presence-only marker could
     * never tell the two apart - that is the whole point of the flock.
     * The daemon idles in the poll-timeout path (a huge poll_timeouts)
     * until SIGTERM flips kd_stop. */
    fixture_reset();
    card_out();
    unlink(marker_path);
    fflush(stdout);
    pid_t kid = fork();
    CHECK(kid >= 0, "the fork for the live-daemon probe");
    if (kid == 0) {
        /* the daemon: an empty queue + real idle polls = alive until the
         * signal (the driver's poll is instant by default - scenario 14
         * pays for the live-daemon window with a 1 ms sleep per poll) */
        fq_i = fq_n = 0;
        poll_timeouts = 100000;
        idle_sleep_us = 1000;
        int rc = kd_main();
        _exit(rc == 0 ? 0 : 1);
    }
    int got_marker = 0;
    for (int i = 0; i < 100 && !got_marker; i++) {
        usleep(100 * 1000);
        got_marker = access(marker_path, F_OK) == 0;
    }
    CHECK(got_marker, "the marker exists while the daemon is alive");
    int mfd = open(marker_path, O_RDWR);
    CHECK(mfd >= 0, "the marker opens for the probe");
    CHECK(flock(mfd, LOCK_EX | LOCK_NB) == -1 && errno == EWOULDBLOCK,
          "the flock is HELD by the live daemon (the hook probes EWOULDBLOCK)");
    close(mfd);
    CHECK(kill(kid, SIGTERM) == 0, "SIGTERM to the daemon");
    int st = 0;
    CHECK(waitpid(kid, &st, 0) == kid, "the daemon reaped");
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0, "the signalled daemon exits cleanly");
    CHECK(access(marker_path, F_OK) != 0, "the marker is unlinked on the signal exit");
    mfd = open(marker_path, O_CREAT | O_RDWR, 0644);
    CHECK(mfd >= 0 && flock(mfd, LOCK_EX | LOCK_NB) == 0,
          "after the death the lock is free again (a stale shell could never hold it)");
    if (mfd >= 0) { flock(mfd, LOCK_UN); close(mfd); }
    unlink(marker_path);

    printf("== 15. a REFUSED map is not re-read on every refresh\n");
    /* the old dedup required kd_src == 1, but a refused map never latches
     * src 1 (the refusal keeps the previous source) - the refused file
     * was re-slurped and re-refused on every refresh until it changed.
     * The mtime+size latch (before the parse) makes it a dedup hit. */
    fixture_reset();
    card_in();
    put_sd("enter = none\nreturn = none\n");     /* refused at boot */
    ev_press(KEY_ENTER);                          /* the boot refusal */
    mark(1);
    ev_press(KEY_ENTER);                          /* the unchanged refused file */
    mark(2);
    ev_press(KEY_ENTER);                          /* still unchanged */
    mut(1, 1003, NULL, NULL, NULL, 0, 0);          /* past the 2 s throttle only */
    mut(2, 1006, NULL, NULL, NULL, 0, 0);
    CHECK(kd_main() == 0, "clean exit");
    CHECK(count_log("REFUSED") == 1,
          "the refused file is refused ONCE (the dedup holds it until it changes)");
    CHECK(emits_at(0, EV_KEY, KEY_ENTER, 1),
          "the stock layout stays active (enter passes through untranslated)");
    CHECK(count_log("enter -> none") == 0, "the refused map never went live");

    printf("== 16. the marker flock is OWNED: a loser never unlinks the winner's\n");
    /* kd_mark loses the flock race to a live predecessor (kd_mark_fd==-1,
     * the predecessor owns the pipeline); the ownership
     * finding: the loser's clean exit must NOT unlink the LIVE owner's
     * marker - the hook's probe would then see no daemon and translate
     * the winner's already-translated virtual stream. */
    fixture_reset();
    card_out();
    unlink(marker_path);
    fflush(stdout);
    pid_t winner = fork();
    CHECK(winner >= 0, "the fork for the flock winner");
    if (winner == 0) {
        fq_i = fq_n = 0;
        poll_timeouts = 100000;
        idle_sleep_us = 1000;
        int rc = kd_main();
        _exit(rc == 0 ? 0 : 1);
    }
    int got = 0;
    for (int i = 0; i < 100 && !got; i++) {
        usleep(100 * 1000);
        got = access(marker_path, F_OK) == 0;
    }
    CHECK(got, "the winner owns the pipeline (the marker exists)");
    pid_t loser = fork();
    CHECK(loser >= 0, "the fork for the flock loser");
    if (loser == 0) {
        /* in the test seam the grab is faked to succeed, so this instance
         * runs the full pipeline and only kd_mark sees the winner's lock */
        fq_i = fq_n = 0;
        poll_timeouts = 100000;
        idle_sleep_us = 1000;
        int rc = kd_main();
        _exit(rc == 0 ? 0 : 1);
    }
    usleep(300 * 1000);                    /* the loser passed kd_mark (it lost the race) */
    CHECK(kill(loser, SIGTERM) == 0, "SIGTERM to the loser");
    int stl = 0;
    CHECK(waitpid(loser, &stl, 0) == loser, "the loser reaped");
    CHECK(WIFEXITED(stl) && WEXITSTATUS(stl) == 0, "the loser exits cleanly");
    CHECK(access(marker_path, F_OK) == 0,
          "the loser's exit leaves the WINNER's marker in place (ownership)");
    {
        int mfd = open(marker_path, O_RDWR);
        CHECK(mfd >= 0 && flock(mfd, LOCK_EX | LOCK_NB) == -1 && errno == EWOULDBLOCK,
              "the winner still HOLDS the flock after the loser's death");
        if (mfd >= 0) close(mfd);
    }
    CHECK(kill(winner, SIGTERM) == 0, "SIGTERM to the winner");
    int stw = 0;
    CHECK(waitpid(winner, &stw, 0) == winner, "the winner reaped");
    CHECK(WIFEXITED(stw) && WEXITSTATUS(stw) == 0, "the winner exits cleanly");
    CHECK(access(marker_path, F_OK) != 0, "the winner's exit removes the marker");
    unlink(marker_path);

    files_reset();
    if (n_fail) {
        printf("KEYMAPD: %d FAILURES\n", n_fail);
        return 1;
    }
    printf("ALL KEYMAPD CHECKS PASSED\n");
    return 0;
}
