/*
 * libdpsmod.so - runtime patches for hiby_player (Oriolus DPS-L2, fw 2021-01-22 x30)
 * loaded with LD_PRELOAD; patches the player in memory only (flash binary untouched).
 *
 * Digital Filter menu (v5): stock 2 entries + NOS
 *
 *   UI index (sysdata key 33) : 0              1              2
 *   label                     : Sharp (stock)  Slow (stock)   NOS
 *   ES9038 mixer value        : 2              3              8 (kernel mod)
 *
 * Patches (each verified against the expected original word first; any mismatch
 * -> nothing is patched):
 *   toggle 0x4a67a8..b0 : s0 = (v+1) & 0x80000001   ->  s0 = (v+1 < 3) ? v+1 : 0
 *   setter 0x48a520/548/54c : value table[2] = 8 (was 0 = fast linear)
 *   setter 0x48a56c     : accept index < 3 (was < 7)
 *   GOT lg_system_data_get / lg_lv_set_textview -> wrappers that replace the
 *     menu value label for index 2 with "NOS".
 *
 * Label text is UTF-16LE: the player loads its UTF-16 .ini strings into
 * 256-char uint16 buffers (lg_get_text_to_data_list).  v4 guessed the encoding
 * from the stock string and picked UTF-8 for non-Latin UI languages (Cyrillic,
 * CJK: 2nd byte != 0) -> "NOS" bytes read as UTF-16 = U+4F4E... (Chinese glyphs).
 *
 * Boot: the player applies the saved filter once in lg_system_main.  6 s after
 * start a helper thread logs the mixer state and applies the saved filter again
 * (amixer), so NOS is active even if the codec was (re)initialised after that.
 *
 * Disable without reflashing: touch /data/mod/disable  (hiby_player.sh then skips LD_PRELOAD)
 * Log: /data/mod/dpsmod.log (rewritten each start; touch /data/mod/nodebug to turn off)
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <stdarg.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <sys/syscall.h>

#define GP 0x771260u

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
    /* toggle: next = (v+1 < 3) ? v+1 : 0   (bltz s0 at 0x4a67b8 stays, never taken) */
    { 0x4a67a8, 0x3c108000, 0x24420001 },   /* lui   s0,0x8000   -> addiu v0,v0,1 */
    { 0x4a67ac, 0x24420001, 0x2c500003 },   /* addiu v0,v0,1     -> sltiu s0,v0,3 */
    { 0x4a67b0, 0x26100001, 0x00108023 },   /* addiu s0,s0,1     -> negu  s0,s0   */
    { 0x4a67b4, 0x00508024, 0x00508024 },   /* and   s0,v0,s0      (unchanged, verified) */
    /* system_if_set_digital_filter value table: [0]=2 [1]=3 [2]=8 */
    { 0x48a520, 0xafa00020, 0xafa00024 },   /* sw zero,32(sp) -> sw zero,36(sp) */
    { 0x48a548, 0x24020001, 0x24020008 },   /* li v0,1        -> li v0,8        */
    { 0x48a54c, 0xafa20024, 0xafa20020 },   /* sw v0,36(sp)   -> sw v0,32(sp)   */
    { 0x48a56c, 0x2c820007, 0x2c820003 },   /* sltiu v0,a0,7  -> sltiu v0,a0,3  */
};
#define NFILT 3
static const int mixer_of[NFILT] = { 2, 3, 8 };

/* Hook prerequisite: the hooked functions compute gp from t9 (lui gp; addiu gp; addu gp,gp,t9),
 * and 15 callers do "lw t9,GOT(lg_system_data_get); bal lg_system_data_get" - i.e. they enter
 * the ORIGINAL with t9 = whatever the GOT slot holds. With the slot pointing at our wrapper the
 * original computed a garbage gp and crashed (device test, stage 4). The player is non-PIE, so
 * gp is always 0x771260: make both prologues load it as a constant, independent of t9. */
static const struct patch hook_patches[] = {
    { 0x4212c0, 0x3c1c0035, 0x3c1c0077 },   /* lg_system_data_get: lui   gp,0x35      -> lui   gp,0x77 */
    { 0x4212c4, 0x279cffa0, 0x279c1260 },   /*                     addiu gp,gp,-96    -> addiu gp,gp,0x1260 */
    { 0x4212c8, 0x0399e021, 0x00000000 },   /*                     addu  gp,gp,t9     -> nop */
    { 0x41fa40, 0x3c1c0035, 0x3c1c0077 },   /* lg_lv_set_textview */
    { 0x41fa44, 0x279c1820, 0x279c1260 },
    { 0x41fa48, 0x0399e021, 0x00000000 },
};

typedef int  (*data_get_t)(int key);
typedef int  (*set_tv_t)(void *obj, int type, const void *text, int extra);
#define GOT_DATA_GET (GP - 32344)     /* lg_system_data_get  0x4212c0 */
#define GOT_SET_TV   (GP - 30948)     /* lg_lv_set_textview  0x41fa40 */
static data_get_t orig_get = (data_get_t)0x4212c0;
static set_tv_t   orig_tv;

static volatile int last33 = -1, pending;

static const uint16_t nos16[] = { 'N', 'O', 'S', 0 };

static int ncalls_get, ncalls_tv, nlabel;

static int my_get(int key)
{
    int v = orig_get(key);
    if (ncalls_get < 3) { ncalls_get++; L("hook data_get(%d) = %d", key, v); }
    if (key == 33) { last33 = v; pending = 1; }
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
        last33 = orig_get(33);
        if (last33 == 2) {
            if (nlabel < 5) {
                const uint8_t *t = text;
                nlabel++;
                L("label NOS for obj %p (stock text starts %02x %02x %02x %02x)",
                  obj, t ? t[0] : 0, t ? t[1] : 0, t ? t[2] : 0, t ? t[3] : 0);
            }
            text = nos16;
        }
    } else if (type != 8) pending = 0;
    return orig_tv(obj, type, text, extra);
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
        L("reapply: saved filter %d out of range (old mod build?) - press Digital Filter once", v);
        return NULL;
    }
    char cmd[256];
    if (dlog) {
        snprintf(cmd, sizeof cmd, "amixer cget " MIXER " 2>&1 | grep ': values=' >> /data/mod/dpsmod.log");
        L("reapply: saved filter %d -> mixer %d; mixer before:", v, mixer_of[v]);
        pthread_mutex_lock(&lmx); fflush(dlog);
        sh(cmd);
        pthread_mutex_unlock(&lmx);
    }
    snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER " %d", mixer_of[v]);
    int st = sh(cmd);
    L("reapply: amixer exit status %d", st);
    return NULL;
}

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
    /* /data/mod/mode: bit0 = code patches (+ boot re-apply), bit1 = label hooks (default 3) */
    int mode = 3;
    FILE *mf = fopen("/data/mod/mode", "r");
    if (mf) { if (fscanf(mf, "%d", &mode) != 1) mode = 3; fclose(mf); }
    L("dpsmod v5: init in %s, mode %d", exe, mode);
    if (!(mode & 3)) { L("dpsmod: mode 0 - loaded, nothing patched"); return; }

    for (unsigned i = 0; i < sizeof patches / sizeof *patches; i++)
        if (*(uint32_t *)patches[i].addr != patches[i].orig) {
            L("patch %u @%#x: found %#x, expected %#x - wrong firmware, nothing patched",
              i, patches[i].addr, *(uint32_t *)patches[i].addr, patches[i].orig);
            return;
        }
    if (*(uint32_t *)GOT_DATA_GET != 0x4212c0 || *(uint32_t *)GOT_SET_TV != 0x41fa40) {
        L("GOT mismatch (%#x %#x) - nothing patched", *(uint32_t *)GOT_DATA_GET, *(uint32_t *)GOT_SET_TV);
        return;
    }

    if (mode & 1) {
        for (unsigned i = 0; i < sizeof patches / sizeof *patches; i++)
            if (patches[i].repl != patches[i].orig && poke(patches[i].addr, patches[i].repl)) {
                L("mprotect failed @%#x", patches[i].addr);
                return;
            }
        L("dpsmod: code patches applied (filters: Sharp, Slow, NOS)");
        pthread_t th;
        if (pthread_create(&th, NULL, reapply, NULL) == 0) pthread_detach(th);
    }
    if (!(mode & 2)) return;

    for (unsigned i = 0; i < sizeof hook_patches / sizeof *hook_patches; i++)
        if (*(uint32_t *)hook_patches[i].addr != hook_patches[i].orig) {
            L("hook prologue @%#x: found %#x, expected %#x - hooks skipped",
              hook_patches[i].addr, *(uint32_t *)hook_patches[i].addr, hook_patches[i].orig);
            return;
        }
    for (unsigned i = 0; i < sizeof hook_patches / sizeof *hook_patches; i++)
        if (poke(hook_patches[i].addr, hook_patches[i].repl)) { L("mprotect failed @%#x", hook_patches[i].addr); return; }
    L("dpsmod: hook prologues made t9-independent");

    orig_get = (data_get_t)*(uint32_t *)GOT_DATA_GET;
    orig_tv  = (set_tv_t)*(uint32_t *)GOT_SET_TV;
    *(uint32_t *)GOT_DATA_GET = (uint32_t)(uintptr_t)my_get;    /* GOT is writable data */
    *(uint32_t *)GOT_SET_TV   = (uint32_t)(uintptr_t)my_tv;
    L("dpsmod: 2 GOT hooks applied");
}
