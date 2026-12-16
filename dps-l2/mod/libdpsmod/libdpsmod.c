/*
 * libdpsmod.so v9 - runtime patches for hiby_player of stock DPS-L2 V1.3
 * (x30 build 2021-06-04).  Loaded with LD_PRELOAD; patches the player in memory
 * only (flash binary untouched).  V1.1 version: libdpsmod_v11.c.
 *
 * Digital Filter menu: all 7 ES9038PRO built-in filters + NOS
 *
 *   UI index (sysdata key 33):  0          1          2         3
 *   label                    :  Fast Min   Slow Min   Fast Lin  Slow Lin
 *   ES9038 mixer value       :  2          3          0         1
 *
 *   UI index                 :  4          5          6         7
 *   label                    :  Apodizing  Hybrid     Brickwall NOS
 *   ES9038 mixer value       :  4          6          7         8 (kernel mod)
 *
 * Index 0/1 = the stock "Sharp"/"Slow" entries (same mixer values), so a saved
 * stock setting keeps its meaning.  Mixer value = reg7 filter_shape (datasheet:
 * 5 is reserved, the stock kernel ignores it).
 *
 * Patches (each verified against the expected V1.3 word first; any mismatch ->
 * nothing is patched):
 *   toggle 0x4a6868..74 : s0 = (v+1) & 0x80000001   ->  s0 = (v+1 < 8) ? v+1 : 0
 *   setter 0x48a4b4     : table[7] (= names[0] stack slot, sp+52) = 8
 *   setter 0x48a54c     : accept index < 8 (was < 7)
 *   setter 0x48a570     : debug-log name pointer = names[1] for every index
 *                         (names[0] slot now holds the int 8)
 *   GOT lg_system_data_get / lg_lv_set_textview -> wrappers that replace the
 *     menu value label with the names above (UTF-16LE, as the player's strings).
 *
 * Hooked functions compute gp from t9, and callers do "lw t9,GOT(f); bal f", i.e.
 * enter the ORIGINAL with t9 = GOT slot = our wrapper -> both prologues are
 * patched to load the constant gp 0x772060 (player is non-PIE).
 *
 * Boot: the player applies the saved filter once in lg_system_main; 6 s after
 * start a helper thread applies it again with amixer (so NOS is active even if
 * the codec was re-initialised after that).
 *
 * Now Playing reel animation (mode bit 2): time-based, 60 fps by default
 *   stock: timer 14 every 50 ms -> idx = (idx+1) & 15 -> 16 frames (22.5 deg steps,
 *   ~20 fps, and slower in practice: see timer quantisation below).
 *   Frame rate: /data/mod/fps = 10|12|15|20|30|60 (default 60).  One revolution per
 *   second, so fps = frames per revolution: only every (60/fps)-th HD frame is
 *   loaded (e.g. 30 fps: 30 frames, ~620 KB of the 32 MB RAM instead of ~1.2 MB) and
 *   redrawn.  60 fps (10 ms timer) is ~3x the stock GUI redraw load on
 *   this single-core CPU, which also decodes the audio.
 *   0x4314d4  li a1,50 -> li a1,P          timer 14 (reel step) interval P = half a
 *                                          frame period (60 fps: 10 ms min, 30 fps: 16 ms)
 *   0x42d75c  frame-step block -> call hd_step(plane, state): picks one of 60 frames
 *             (turntable\hd\00..59.png, 6 deg steps, made by gen_turntable_hd.py)
 *             from the real time, 1 revolution/s, reversed while rewinding; returns
 *             NULL when the frame did not change -> no redraw.  If the HD frames are
 *             missing it falls back to the stock 16-frame stepping.
 *   0x4908fc  lg_timer_deal: timers advance by the REAL elapsed ms instead of the
 *             gcd "base" period.  Stock: deal runs at most once per GUI loop (>= 10 ms)
 *             but adds only gcd(all intervals) - with a 10 ms timer every other UI
 *             timer (progress, clock) would run slow.
 *
 * Disable without reflashing: touch /data/mod/disable (hiby_player.sh then skips LD_PRELOAD)
 * Button remapping: SD card dpsmod/keymap.txt, see keymap.inc
 * Log: /data/mod/dpsmod.log (rewritten each start; touch /data/mod/nodebug to turn off)
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <stdarg.h>
#include <uchar.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>

#define VER 9
#define GP 0x772060u

static FILE *dlog;
static pthread_mutex_t lmx = PTHREAD_MUTEX_INITIALIZER;
static void L(const char *fmt, ...)
{
    if (!dlog) return;
    pthread_mutex_lock(&lmx);
    va_list ap; va_start(ap, fmt); vfprintf(dlog, fmt, ap); va_end(ap);
    fputc('\n', dlog); fflush(dlog);
    pthread_mutex_unlock(&lmx);
}

struct patch { uint32_t addr, orig, repl; };
static const struct patch patches[] = {
    /* toggle: next = (v+1 < 8) ? v+1 : 0   (bltz s0 at 0x4a6878 stays, never taken) */
    { 0x4a6864, 0x24040021, 0x24040021 },   /* li    a0,33         (delay slot of data_get, verified) */
    { 0x4a6868, 0x3c108000, 0x24420001 },   /* lui   s0,0x8000  -> addiu v0,v0,1 */
    { 0x4a686c, 0x24420001, 0x2c500008 },   /* addiu v0,v0,1    -> sltiu s0,v0,8 */
    { 0x4a6870, 0x26100001, 0x00108023 },   /* addiu s0,s0,1    -> negu  s0,s0   */
    { 0x4a6874, 0x00508024, 0x00508024 },   /* and   s0,v0,s0      (unchanged, verified) */
    /* system_if_set_digital_filter (0x48a4a0): value table sp+24.. = [2,3,0,1,4,6,7] + [7]=8 */
    { 0x48a4b4, 0x244282fc, 0x24020008 },   /* addiu v0,v0,-32004 -> li v0,8 */
    { 0x48a4b8, 0xafa20034, 0xafa20034 },   /* sw    v0,52(sp)       (unchanged, verified) */
    { 0x48a54c, 0x2c820007, 0x2c820008 },   /* sltiu v0,a0,7 -> sltiu v0,a0,8 */
    { 0x48a570, 0x8e07001c, 0x8fa70038 },   /* lw a3,28(s0)  -> lw a3,56(sp) */
};
#define NFILT 8
static const int mixer_of[NFILT] = { 2, 3, 0, 1, 4, 6, 7, 8 };
static const char16_t *const label_of[NFILT] = {
    u"Fast Min-Phase", u"Slow Min-Phase", u"Fast Linear", u"Slow Linear",
    u"Apodizing", u"Hybrid", u"Brickwall", u"NOS",
};

static const struct patch hook_patches[] = {
    { 0x4212c0, 0x3c1c0035, 0x3c1c0077 },   /* lg_system_data_get: lui   gp,0x35    -> lui   gp,0x77 */
    { 0x4212c4, 0x279c0da0, 0x279c2060 },   /*                     addiu gp,gp,3488 -> addiu gp,gp,0x2060 */
    { 0x4212c8, 0x0399e021, 0x00000000 },   /*                     addu  gp,gp,t9   -> nop */
    { 0x41fa40, 0x3c1c0035, 0x3c1c0077 },   /* lg_lv_set_textview */
    { 0x41fa44, 0x279c2620, 0x279c2060 },
    { 0x41fa48, 0x0399e021, 0x00000000 },
};

typedef int  (*data_get_t)(int key);
typedef int  (*set_tv_t)(void *obj, int type, const void *text, int extra);
#define GOT_DATA_GET (GP - 32344)     /* lg_system_data_get  0x4212c0 */
#define GOT_SET_TV   (GP - 30948)     /* lg_lv_set_textview  0x41fa40 */
static data_get_t orig_get = (data_get_t)0x4212c0;
static set_tv_t   orig_tv;

static volatile int pending;
static int ncalls_get, ncalls_tv, nlabel;

static int my_get(int key)
{
    int v = orig_get(key);
    if (ncalls_get < 3) { ncalls_get++; L("hook data_get(%d) = %d", key, v); }
    if (key == 33) pending = 1;
    else if (key != 4) pending = 0;            /* 4 = language, read while fetching the label */
    return v;
}

static int my_tv(void *obj, int type, const void *text, int extra)
{
    if (ncalls_tv < 3) { ncalls_tv++; L("hook set_textview(%p, %d, %p, %d)", obj, type, text, extra); }
    if (pending && type == 8) {
        pending = 0;
        /* re-read: in the toggle path key 33 was read BEFORE the increment (old value);
         * by now lg_system_data_set(33, new) has run, so this is the value being shown */
        int v = orig_get(33);
        if (v >= 0 && v < NFILT) {
            if (nlabel < 5) {
                const uint8_t *t = text;
                nlabel++;
                L("label %d for obj %p (stock text starts %02x %02x %02x %02x)",
                  v, obj, t ? t[0] : 0, t ? t[1] : 0, t ? t[2] : 0, t ? t[3] : 0);
            }
            text = label_of[v];
        }
    } else if (type != 8) pending = 0;
    return orig_tv(obj, type, text, extra);
}

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000u + ts.tv_nsec / 1000000u;
}

static int poke(uint32_t addr, uint32_t val)
{
    uintptr_t pg = addr & ~(uintptr_t)4095;
    if (mprotect((void *)pg, 4096, PROT_READ | PROT_WRITE | PROT_EXEC)) return -1;
    *(volatile uint32_t *)addr = val;
    mprotect((void *)pg, 4096, PROT_READ | PROT_EXEC);
    syscall(SYS_cacheflush, (void *)addr, 4, 3 /* BCACHE */);
    return 0;
}

static int sh(const char *cmd)
{
    /* vfork-based spawn: no copy of the player's address space (32 MB RAM box) */
    char *argv[] = { "sh", "-c", (char *)cmd, NULL };
    char *envp[] = { "PATH=/usr/bin:/bin:/usr/sbin:/sbin", NULL };   /* no LD_PRELOAD for children */
    posix_spawnattr_t at;
    pid_t pid;
    int st = -1;
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_USEVFORK);
    if (posix_spawn(&pid, "/bin/sh", NULL, &at, argv, envp) == 0)
        while (waitpid(pid, &st, 0) < 0) ;
    posix_spawnattr_destroy(&at);
    return st;
}

#define MIXER "name='ES9038_PRO Digital Filter'"
static void *reapply(void *arg)
{
    (void)arg;
    sleep(6);
    int v = orig_get(33);                      /* plain read of the loaded sysdata struct */
    if (v < 0 || v >= NFILT) {
        L("reapply: saved filter %d out of range - press Digital Filter once", v);
        return NULL;
    }
    char cmd[256];
    if (dlog) {
        snprintf(cmd, sizeof cmd, "amixer cget " MIXER " 2>&1 | grep ': values=' >> /data/mod/dpsmod.log");
        L("reapply: saved filter %d -> mixer %d; mixer before:", v, mixer_of[v]);
        uint32_t t0 = now_ms();
        pthread_mutex_lock(&lmx); fflush(dlog);
        int cst = sh(cmd);
        pthread_mutex_unlock(&lmx);
        L("reapply: amixer cget status %d (%u ms)", cst, now_ms() - t0);
    }
    snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER " %d", mixer_of[v]);
    uint32_t t0 = now_ms();
    int st = sh(cmd);
    L("reapply: amixer cset exit status %d (%u ms)", st, now_ms() - t0);
    return NULL;
}

static int verify(const struct patch *p, unsigned n, const char *what)
{
    for (unsigned i = 0; i < n; i++)
        if (*(uint32_t *)p[i].addr != p[i].orig) {
            L("%s @%#x: found %#x, expected %#x - not the V1.3 player, %s skipped",
              what, p[i].addr, *(uint32_t *)p[i].addr, p[i].orig, what);
            return -1;
        }
    return 0;
}

static int apply(const struct patch *p, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        if (p[i].repl != p[i].orig && poke(p[i].addr, p[i].repl)) {
            L("mprotect failed @%#x", p[i].addr);
            return -1;
        }
    return 0;
}
#define N(a) (sizeof a / sizeof *a)

/* ---------------- Now Playing reel animation ---------------- */
#define HD_N      60          /* frames per revolution (6 deg) */
#define HD_REV_MS 1000        /* one revolution per second */
#define RES_TT1   123         /* resource id of playing\turntable\1.png */
#define PL_IDX    2648        /* plane: stock frame index (0..15), read by other code */
#define PL_IMG    196         /* plane: 16 stock frame handles */
typedef char *(*res_str_t)(int id, char *buf);            /* lg_get_res_str 0x41e020 */
typedef void *(*img_load_t)(const char *path, int cmode); /* lg_image_load  0x45e5e0 */
static void *hd_img[HD_N];
static int hd_fps = 60;       /* frames per second = frames per revolution, divides HD_N */
static int hd_skip = 1;       /* use every hd_skip-th HD frame */
static int hd_ok;             /* 0 = not tried, 1 = loaded, -1 = failed -> stock */
static uint32_t hd_last_ms, hd_phase;
static int hd_last_f = -1;
static void *hd_last_p;

static void hd_load(void)
{
    char path[320];
    memset(path, 0, sizeof path);
    ((res_str_t)0x41e020)(RES_TT1, path);       /* z:\litegui\theme1\playing\turntable\1.png */
    size_t n = strlen(path);
    if (n < 6 || n > 260 || strcmp(path + n - 5, "1.png") || (path[n - 6] != '\\' &&path[n - 6] != '/')) {
        L("anim: unexpected resource path '%s' - stock animation", path);
        hd_ok = -1;
        return;
    }
    char sep = path[n - 6];
    uint32_t t0 = now_ms();
    for (int i = 0; i < HD_N; i += hd_skip) {
        snprintf(path + n - 5, sizeof path - (n - 5), "hd%c%02d.png", sep, i);
        if (!(hd_img[i] = ((img_load_t)0x45e5e0)(path, 0))) {
            L("anim: cannot load %s - stock animation", path);
            hd_ok = -1;
            return;
        }
    }
    L("anim: %d frames loaded in %u ms (%d fps, last %s)", hd_fps, now_ms() - t0, hd_fps, path);
    hd_ok = 1;
}

/* called from the patched frame-step block (GUI thread, timer 14) */
static void *hd_step(uint8_t *pl, int state)
{
    if (!hd_ok) hd_load();
    if (hd_ok < 0) {                            /* stock behaviour */
        int i = (*(int *)(pl + PL_IDX) + (state == 2 ? 15 : 1)) & 15;
        *(int *)(pl + PL_IDX) = i;
        return *(void **)(pl + PL_IMG + 4 * i);
    }
    uint32_t t = now_ms(), dt = t - hd_last_ms;
    hd_last_ms = t;
    if (dt > 100) dt = 0;                       /* first tick / resumed after pause: no jump */
    hd_phase = state == 2 ? (hd_phase + HD_REV_MS - dt % HD_REV_MS) % HD_REV_MS
                          : (hd_phase + dt) % HD_REV_MS;
    int f = hd_phase * hd_fps / HD_REV_MS * hd_skip;            /* only loaded frames */
    if (f == hd_last_f && pl == hd_last_p) return NULL;     /* unchanged: skip redraw */
    hd_last_f = f;
    hd_last_p = pl;
    *(int *)(pl + PL_IDX) = f * 16 / HD_N;      /* nearest stock frame, for the stock readers */
    return hd_img[f];
}

static struct patch anim_patches[] = {
    /* lg_timer_deal: s8 = real elapsed ms instead of the gcd base period */
    { 0x4908fc, 0x8c5e0000, 0x8c420000 },   /* lw   s8,0(v0)    -> lw   v0,0(v0)   (base) */
    { 0x490900, 0x02431823, 0x0243f023 },   /* subu v1,s2,v1    -> subu s8,s2,v1   (elapsed) */
    { 0x490904, 0x007e182b, 0x03c2182b },   /* sltu v1,v1,s8    -> sltu v1,s8,v0   (elapsed < base) */
    /* music_playing_plane_create: lg_timer_set(14, 50 -> P ms, step cb), P set at runtime */
    { 0x4314d4, 0x24050032, 0x24050010 },
    /* frame step (0x42d700), v1 = plane->state(2636): call hd_step(s0, v1) */
    { 0x42d75c, 0x8e020a58, 0 },            /* lui  t9,%hi(hd_step)   (filled in at runtime) */
    { 0x42d760, 0x24440030, 0 },            /* ori  t9,t9,%lo(hd_step) */
    { 0x42d764, 0x00042080, 0x02002021 },   /* move a0,s0 */
    { 0x42d768, 0x02042021, 0x0320f809 },   /* jalr t9            (ra/s-regs saved, gp reloaded at 42d7a4) */
    { 0x42d76c, 0x8c920004, 0x00602821 },   /* move a1,v1 */
    { 0x42d770, 0x24040002, 0x10400020 },   /* beqz v0,42d7f4     (unchanged frame -> epilogue) */
    { 0x42d774, 0x10640025, 0x00409021 },   /* move s2,v0 */
    { 0x42d778, 0x3c038000, 0x10000006 },   /* b    42d794        (stock "set image + redraw" x2) */
    { 0x42d77c, 0x24420001, 0x00000000 },   /* nop */
    { 0x42d780, 0x2463000f, 0x2463000f },   /* rest of the old block: dead, verified only */
    { 0x42d784, 0x00431024, 0x00431024 },
    { 0x42d788, 0x04400025, 0x04400025 },
    { 0x42d78c, 0x00000000, 0x00000000 },
};

static void anim_init(void)
{
    uint32_t f = (uint32_t)(uintptr_t)hd_step;
    FILE *ff = fopen("/data/mod/fps", "r");
    if (ff) {
        int v;
        if (fscanf(ff, "%d", &v) == 1 && v >= 10 && v <= HD_N && HD_N % v == 0) hd_fps = v;
        else L("anim: /data/mod/fps must be 10, 12, 15, 20, 30 or 60 - using %d", hd_fps);
        fclose(ff);
    }
    hd_skip = HD_N / hd_fps;
    int period = 1000 / hd_fps / 2;                 /* tick twice per frame: no beat/judder */
    if (period < 10) period = 10;                   /* GUI loop granularity */
    anim_patches[3].repl = 0x24050000 | period;
    anim_patches[4].repl = 0x3c190000 | f >> 16;
    anim_patches[5].repl = 0x37390000 | (f & 0xffff);
    if (verify(anim_patches, N(anim_patches), "anim patches") || apply(anim_patches, N(anim_patches))) return;
    L("dpsmod: reel animation patched (hd_step @%#x, %d fps, timer %d ms)", f, hd_fps, period);
}

#include "keymap.inc"

__attribute__((constructor)) static void dpsmod_init(void)
{
    char exe[256] = {0};
    if (readlink("/proc/self/exe", exe, sizeof exe - 1) <= 0 || !strstr(exe, "hiby_player")) return;
    if (access("/data/mod/nodebug", F_OK) != 0) {
        /* truncate, then append mode: amixer output is appended to the same file */
        FILE *f = fopen("/data/mod/dpsmod.log", "w");
        if (f) fclose(f);
        dlog = fopen("/data/mod/dpsmod.log", "a");
    }
    /* /data/mod/mode: bit0 = code patches (+ boot re-apply), bit1 = label hooks,
     * bit2 = HD reel animation (default 7) */
    int mode = 7;
    FILE *mf = fopen("/data/mod/mode", "r");
    if (mf) { if (fscanf(mf, "%d", &mode) != 1) mode = 7; fclose(mf); }
    L("dpsmod v%d (V1.3 player): init in %s, mode %d", VER, exe, mode);
    km_init();                          /* button remapping: independent of the mode bits */
    if (!(mode & 7)) { L("dpsmod: mode 0 - loaded, nothing patched"); return; }

    if (mode & 4) anim_init();          /* independent of the filter patches */

    if (verify(patches, N(patches), "code patches")) return;
    if (*(uint32_t *)GOT_DATA_GET != 0x4212c0 || *(uint32_t *)GOT_SET_TV != 0x41fa40) {
        L("GOT mismatch (%#x %#x) - nothing patched", *(uint32_t *)GOT_DATA_GET, *(uint32_t *)GOT_SET_TV);
        return;
    }

    if (mode & 1) {
        if (apply(patches, N(patches))) return;
        L("dpsmod: code patches applied (8 entries: 7 filters + NOS)");
        pthread_t th;
        if (pthread_create(&th, NULL, reapply, NULL) == 0) pthread_detach(th);
    }
    if (!(mode & 2)) return;

    if (verify(hook_patches, N(hook_patches), "hooks") || apply(hook_patches, N(hook_patches))) return;
    L("dpsmod: hook prologues made t9-independent");

    orig_get = (data_get_t)*(uint32_t *)GOT_DATA_GET;
    orig_tv  = (set_tv_t)*(uint32_t *)GOT_SET_TV;
    *(uint32_t *)GOT_DATA_GET = (uint32_t)(uintptr_t)my_get;    /* GOT is writable data */
    *(uint32_t *)GOT_SET_TV   = (uint32_t)(uintptr_t)my_tv;
    L("dpsmod: 2 GOT hooks applied");
}
