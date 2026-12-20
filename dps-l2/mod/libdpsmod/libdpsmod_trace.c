/*
 * libdpsmod_trace.so - libdpsmod v9 + the dps-l2-rea framework-discovery
 * hooks.  SAME runtime patches as v9, PLUS two word-verified trace hooks into
 * the play-settings screen (the Music Setting list) and full textview/key
 * logging with caller addresses, written to /data/.dpsmod/dpsmod.log.  Purpose:
 * reveal (1) the framework's row-loop caller, (2) the per-row label provider
 * and its vtable method, (3) the click dispatch flow incl. which rows open
 * dialogs, (4) every label/version string shown through set_textview and who
 * set it.  One device session with this build replaces weeks of static RE.
 *
 * Trace hooks (each block verified against the expected V1.3 words first):
 *   create 0x4a6170..80 : the per-row viewgroup creation in the settings
 *                         screen's create path -> tr_create(row, app_sp):
 *                         logs the row index, the dispatcher frame's saved ra
 *                         (= the row-loop caller!), param_1, and the label
 *                         provider at param_1+0x68 incl. its vtable method;
 *                         then replays lg_create_object(5, "lg_viewgroup").
 *   click  0x4a66b0..c4 : the row-click dispatch (table[row+9] at 0x695250,
 *                         bound < 8) -> tr_click(row, app_sp): logs the row
 *                         and the click fn's saved ra, then replays the
 *                         dispatch (returns the case target; the patched
 *                         block's original `jr v0` jumps to it).
 *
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
 *   Frame rate: /data/.dpsmod/fps = 10|12|15|20|30|60 (default 60).  One revolution per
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
 * Disable without reflashing: touch /data/.dpsmod/disable (hiby_player.sh then skips LD_PRELOAD)
 * Button remapping: SD card dpsmod/keymap.txt, see keymap.inc
 * Log: /data/.dpsmod/dpsmod.log (rewritten each start; touch /data/.dpsmod/nodebug to turn off)
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdarg.h>
#include <uchar.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <errno.h>
#include <time.h>

#define VER 54   /* build 206r4 (report §29.13, the THIRD review round):
                   * the VER 53 tree re-rolled before any flash with the
                   * third review's fixes (issues 1, 2, 4, 5; the scrobbler
                   * STALL issue 3 is ACCEPTED AS-IS, the owner's call -
                   * documented in §29.13):
                   * (1) STATE-AWARE FAILED-PICK RECONCILE: a failed pick
                   * re-reads reg 37 under the lock before reconciling -
                   * a previous character still verified-engaged (5) is
                   * KEPT (the old unconditional stock-shape reconcile
                   * DISengaged it and left the row claiming a character
                   * the chip stopped playing); a verified DISENGAGED (0)
                   * commits the row to Standard + the saved-shape
                   * reconcile; an unreadable reg 37 keeps the VER 53
                   * reconcile.  The failed boot tick reconciles through
                   * the same helper.
                   * (2) THE TICK RECONCILES PER FAILED EDGE: the boot
                   * reapply reconciles (state-aware) under the SAME lock
                   * hold on every rc == -2 apply, not only at give-up - a
                   * one-edge-then-pause session no longer leaves the
                   * volumes raw-muted / the shape bits cleared for 24 h.
                   * (3) SCROBBLER: the STALL resume-discard issue is
                   * deliberately KEPT AS-IS (accepted tradeoff, the
                   * owner's call - scrobbled stays 1.7; see §29.13).
                   * (4) THE KERNEL-TABLE GATE IS A PERSISTENT, TWO-CAUSE
                   * STATE: an identity refusal or a /dev/mem read failure
                   * now ARMS the gate too (a stock/junk/crashed table
                   * must never be uploaded by a later `cset 8`), the gate
                   * is PERSISTED to /data/.dpsmod/kmemgate so it survives
                   * player restarts (checked at init, cleared only on a
                   * read-verified pass), and the UNTRUSTED arm is NEVER
                   * repaired (a blind unity write into a stock kernel's
                   * rodata is exactly the VER 53 catastrophe; only the
                   * DIRTY arm - our own broken swap - re-attempts the
                   * verified repair).  The post-cset restore and the
                   * partial-write repair now run the READ-VERIFIED
                   * fir_kmem_repair() (write + read + memcmp), so a write
                   * that reports success but leaves stale bytes latches
                   * the gate instead of leaving a personality table in
                   * kernel memory.
                   * (5) THE REMAINING TOCTOU/FALLBACK WINDOWS: the boot
                   * give-up re-reads the firchar state under the lock and
                   * hands the chip to a newer pick instead of stomping it
                   * (and the retry budget RESETS on adopt); the t+6
                   * saved-filter guard re-reads data33 under the lock (a
                   * Digital Filter pick at t+5.9 is no longer overwritten
                   * by the stale saved cset); a gated Digital-Filter NOS
                   * pick whose raw script fails runs the volume/iir
                   * restore cset before returning; and the IIR / DPLL /
                   * reg-13 / scale workers commit their state files only
                   * after a successful apply (a failed cset no longer
                   * leaves the row claiming a value the chip never got).
                   * VER 53 = build 206r4 (report §29.13, the SECOND review round):
                  * the VER 52 tree re-rolled before any flash with the
                  * second review's fixes:
                  * (1) IDENTITY: fir_hiby_ref is EXCLUDED from the
                  * kernel-table allow-list - it is the stock V1.3 table
                  * verbatim (by design: the personality reproduces HiBy's
                  * own pulse), so admitting it admitted an unpatched
                  * STOCK kernel, whose rodata the route would corrupt.
                  * A crashed HiBy-Ref swap self-heals via the script.
                  * (2) TRANSACTIONAL LOCKING: fir_apply holds fir_mx
                  * across the state read + write + apply + verify + the
                  * failure reconcile (no unlock window for a newer pick
                  * to be stomped by a stale reconcile); the boot tick
                  * locks BEFORE its state re-check and honors the apply
                  * return; filt_apply commits data33/firchar only after
                  * a successful cset.
                  * (3) FAILED PICKS ROLL BACK: the state file returns to
                  * the previous character when a pick does not land -
                  * the row claims what plays.  Standard failures are
                  * handled too, and the disengage is VERIFIED (reg37==0;
                  * reg37==5 for saved-NOS, which re-engages kernel NOS).
                  * (4) THE DIRTY TABLE IS A STATE: the unity restore is
                  * retried and read-verified; the dead latch re-attempts a
                  * VERIFIED repair before every refusal (self-heal); and
                  * while gated every cset-8 path (filt 7, the reconciles,
                  * Standard-with-saved-NOS, the boot saved-7 cset) is
                  * redirected away from the kernel cave (the raw NOS
                  * engage, or a skip + log at rails-down boot).
                  * (5) BOOT: the give-up reconcile (shape re-asserted,
                  * row back to Standard), the F8 early-pick guard under
                  * fir_mx before the t+6 saved-filter cset, and the
                  * saved-NOS-boot skip while gated (the audio-edge retry
                  * stays the 207 work item).
                  * (6) fir.sh IS FAIL-FAST: set -e - a failed raw write
                  * can no longer be masked by the closing amixer cset;
                  * the saved-NOS close carries a volume-restore fallback.
                  * VER 52 = build 206r4 (report §29.13, the PRE-FLASH review round):
                  * the kernel-table route (VER 51) plus the review's
                  * correctness fixes, none of which have shipped:
                  * (1) SERIALIZATION: a process-wide fir_mx now covers
                  * every FIR apply (the /dev/mem table swap -> the cave
                  * cset -> the unity restore), the Digital Filter pick's
                  * cset, and the boot reapply's saved-filter cset - the
                  * review's race: an uncoordinated cset 8 during a table
                  * swap makes the cave upload a mixed/wrong table and
                  * both appliers "succeed" (the reg-37 verify cannot see
                  * WHICH table is engaged).  The boot tick also re-reads
                  * firchar_state() AFTER its 500 ms resume wait and
                  * abandons the apply if the pick moved (the stale-fv
                  * stomp window).  The Digital Filter pick resets the
                  * firchar state BEFORE its cset now (the boot thread
                  * could re-apply a dead personality in the old order's
                  * window).
                  * (2) TABLE-SWAP SAFETY: a pre-write identity read - the
                  * kernel table must match the unity pulse or one of our
                  * personalities before the fast path runs (a wrong
                  * address / a foreign kernel / a crash-mid-swap leaves
                  * it as "unexpected" -> refuse, script fallback, never
                  * blind-write); a partial write ALWAYS attempts the
                  * unity restore; a failed restore sets fir_kmem_dead for
                  * the session (script route only after that).
                  * (3) REAL STATUS: sh() loops on waitpid only for EINTR
                  * (the old `while (waitpid() < 0);` spun forever on
                  * ECHILD) and returns the DECODED exit status; the cave
                  * cset failing now fails the apply instead of logging
                  * and returning 0; a menu pick VERIFIES the engagement
                  * (the two-pass dmesg count: a NACKed readback that
                  * printks nothing can never be confirmed by a stale
                  * ring line) and, on failure, re-asserts the saved
                  * Digital Filter shape (FIR_EN(1) clears the cache's
                  * shape bits even when every I2C NACKed - a failed pick
                  * must not leave the chip at shape 000).
                  * (4) THE STANDARD RECONCILIATION: Standard's script now
                  * closes with the SAVED Digital Filter shape's cset
                  * (mixer_of[data33], or 8 = kernel NOS when the saved
                  * filter IS NOS) and only falls back to the IIR cave
                  * when the saved index is unknown - the old unconditional
                  * 9+iir closing left the chip at shape 000 (Fast Linear)
                  * while the row/label still claimed the saved shape, a
                  * regression the kernel-table route introduced (the old
                  * script route never cleared the shape bits).
                  * (5) THE FRESH-BOOT CONTRACT: the boot reapply now
                  * ALWAYS asserts DPLL + the reg-13 pattern (absent state
                  * files = the displayed defaults, DPLL 15 / all-off
                  * 0xC0) instead of skipping when no pick exists - the
                  * shipped kernels' cache defaults are the A2l set
                  * (reg12 0x1A = DPLL 1, reg13 0xE0 = jitter ON), so a
                  * fresh boot lied about both rows; an out-of-range saved
                  * filter skips only the filter cset now (the whole
                  * reapply no longer aborts); the DPLL parse rides
                  * dpll_state() (the old local parse defaulted corrupt
                  * files to 1 while the row clamped to 15).
                  * (6) SMALL: filt_apply bounds-guards its index (the
                  * harness called it with 8 = real OOB UB); scale_open
                  * loads only the row's own bar image (the old code
                  * loaded iir_scale.png on every open and leaked it for
                  * the DPLL row; the dialog-create failure path leaked
                  * all three).
                  * VER 51 = build 206r4 (report §29.13): the round-7 device
                  * probe + re-disassembly.  (1) The FIR apply routes through the
                  * re-disassembly.  (1) The FIR apply routes through the
                  * KERNEL's own NOS cave: our 128-word stage-1 table is
                  * written into the kernel table via /dev/mem (phys
                  * 0x41d5a4; lseek+write, never mmap - the kernel's copy
                  * runs through its own cached direct-map alias, the same
                  * one Audio_FIR_Init reads, so there is no user/kernel
                  * cache-alias pair; the O_SYNC mmap route would instead
                  * create an uncached alias and a stale-cache hazard),
                  * `amixer cset ...Digital Filter 8` fires the cave
                  * (ALL-EIGHT-reg setter mute -> 200 ms -> Audio_FIR_Init
                  * at kernel speed -> FIR_EN(1): reg37=5 + shape bits 000
                  * in the cache -> 200 ms -> restore), then the unity
                  * pulse is written back so the stock DF->NOS entry stays
                  * honest.  ~6.5-9 s of test-node echo writes become
                  * ~0.5-1 s.  The old script route (with the corrected
                  * mute set, below) stays as the automatic fallback when
                  * /dev/mem cannot be opened.
                  * (2) The fallback script's mute is now ALL EIGHT
                  * volume regs (16-23 <- 0xFF).  The round-7 probe
                  * (reg-20 readback 0xFF while playback continued at
                  * normal level) + the complete setter re-disassembly
                  * (es9038pro_set_lrch_volume 0x8034b96c chip-writes regs
                  * 0x14/0x16/0x10/0x12 = 20/22/16/18; 0x8034b8d8 mirrors
                  * with 21/23/17/19 - the round-5 decode stopped after the
                  * first two calls and missed the post-epilogue pair)
                  * settled it: the setters touch every volume reg, the
                  * cave's closing cset mutes and restores all eight from
                  * the driver cache, so the full raw mute is exactly
                  * invertible.  The old 20-23-only mute was INAUDIBLE
                  * (half the converter set).  Corrected in place: the
                  * round-5 "stuck mute" was NOT the volume registers -
                  * the flashed 206 carried the §29.10 scrambled emit, the
                  * garbage filter was the silence, and the stream-start
                  * filter re-assert (stub 3, reg37<-0) is what cleared it.
                  * VER 50 = build 206r3 (report §29.12): the value-parsed
                  * reg-37 verify (the kernel printk does not zero-pad),
                  * the per-tick state re-read + FIR_REAPPLY_MAX budget,
                  * the stock absent-state defaults, S38, and the §29.10
                  * LSB-first emit fix.  Supersedes VER 49 (206r2), 48 (the
                  * unflashed first r2 candidate), 47 (206). S92 -> 54 */
#define GP 0x772060u

/* build 206: the state directory moved /data/mod -> /data/.dpsmod (hidden from
 * mass-storage browsing of any /data export, one naming story with the SD
 * mirror <SD>/.dpsmod).  S92's version-mismatch block migrates the surviving
 * user files (keymap, iir/dpll/jit/dith/thd, fps, scrobble, the scrobbler
 * history) on the first 206 boot.  The macro exists so the QEMU harness can
 * point the mod at a scratch directory (tests/scale_harness.c). */
#ifndef MODDIR
#define MODDIR  "/data/.dpsmod"
#endif
#define SDMODDIR "/mnt/sd_0/.dpsmod"

static FILE *dlog;
static pthread_mutex_t lmx = PTHREAD_MUTEX_INITIALIZER;

/* dps-l2-rea v12.13: the production switch.  The debug builds (the whole
 * v10-v12 campaign) run with the full instrument - every hook narrates
 * itself into /data/.dpsmod/dpsmod.log (mirrored to the card), the readback
 * windows harvest the kernel's register dumps.  The FINAL build compiles
 * all of that away: L() is a no-op macro, the log open and the readback
 * shells are gated out, and the .so carries only the functional patches.
 * Flip the define to 0 and rebuild to get the diagnostic instrument back
 * - the tracing code is all still here, nothing was deleted. */
#define DPSMOD_FINAL 1

#if DPSMOD_FINAL
#define L(...) do {} while (0)
#else
static void L(const char *fmt, ...)
{
    if (!dlog) return;
    pthread_mutex_lock(&lmx);
    va_list ap; va_start(ap, fmt); vfprintf(dlog, fmt, ap); va_end(ap);
    fputc('\n', dlog); fflush(dlog);
    pthread_mutex_unlock(&lmx);
}
#endif

struct patch { uint32_t addr, orig, repl; };
static const struct patch patches[] = {
    /* toggle: next = (v+1 < 8) ? v+1 : 0  (dps-l2-rea v11: back to the mod author's
     * proven 8 pure filter entries - the IIR toggle moved to its own row click)
     *   (bltz s0 at 0x4a6878 stays, never taken) */
    { 0x4a6864, 0x24040021, 0x24040021 },   /* li    a0,33         (delay slot of data_get, verified) */
    { 0x4a6868, 0x3c108000, 0x24420001 },   /* lui   s0,0x8000  -> addiu v0,v0,1 */
    { 0x4a686c, 0x24420001, 0x2c500008 },   /* addiu v0,v0,1    -> sltiu s0,v0,8 */
    { 0x4a6870, 0x26100001, 0x00108023 },   /* addiu s0,s0,1    -> negu  s0,s0   */
    { 0x4a6874, 0x00508024, 0x00508024 },   /* and   s0,v0,s0      (unchanged, verified) */
    /* system_if_set_digital_filter (0x48a4a0): value table sp+24.. = [2,3,0,1,4,6,7] + [7]=8 */
    { 0x48a4b4, 0x244282fc, 0x24020008 },   /* addiu v0,v0,-32004 -> li v0,8 (slot 7, as the mod) */
    { 0x48a4b8, 0xafa20034, 0xafa20034 },   /* sw    v0,52(sp)       (unchanged, verified) */
    { 0x48a54c, 0x2c820007, 0x2c820008 },   /* sltiu v0,a0,7 -> sltiu v0,a0,8 */
    { 0x48a570, 0x8e07001c, 0x8fa70038 },   /* lw a3,28(s0)  -> lw a3,56(sp) (debug name = names[1],
                                               slot 0x34 holds the int 8 again) */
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
static int  firchar_state(void);      /* build 206: defined with the FIR block (needed
                                       * early - the my_tv row-1 label reads it, v48) */
static data_get_t orig_get = (data_get_t)0x4212c0;
static set_tv_t   orig_tv;

static volatile int pending;
static int ncalls_get, ncalls_tv, nlabel, tr_tv;

static int my_get(int key)
{
    int v = orig_get(key);
    if (ncalls_get < 400) {
        ncalls_get++;
        L("TRACE get(%d)=%d ra=%p", key, v, __builtin_return_address(0));
    }
    if (key == 33) pending = 1;
    else if (key != 4) pending = 0;            /* 4 = language, read while fetching the label */
    return v;
}

static int my_tv(void *obj, int type, const void *text, int extra)
{
    if (ncalls_tv < 3) { ncalls_tv++; L("hook set_textview(%p, %d, %p, %d)", obj, type, text, extra); }
    if (tr_tv < 400) {
        tr_tv++;
        char b[56]; int n = 0;
        if ((type == 3 || type == 8) && text) {
            const uint16_t *p = (const uint16_t *)text;
            for (int i = 0; i < 24 && p[i] && n < 50; i++)
                b[n++] = (p[i] < 128) ? (char)p[i] : '?';
        }
        b[n] = 0;
        L("TRACE tv: type=%d ra=%p obj=%p '%s'", type, __builtin_return_address(0), obj, b);
    }
    /* dps-l2-rea: rebrand the displayed firmware version EV1.3 -> 2.0.3
     * (the About screen's stock string is "EV1.3" - evaluation version) */
    if (text && (type == 3 || type == 8)) {
        const uint16_t *vp = (const uint16_t *)text;
        if (vp[0] == u'E' && vp[1] == u'V' && vp[2] == u'1' &&
            vp[3] == u'.' && vp[4] == u'3' && vp[5] == 0) {
            L("TRACE version: 'EV1.3' rebranded to 2.0.3 (ra=%p)", __builtin_return_address(0));
            text = u"2.0.3";
        }
    }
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
            /* v48 (§29.9): while a FIR character is engaged the custom table,
             * not the picked shape, is what plays - reg 37's route.  Row 1's
             * label re-pulls live on every settings-list repaint (incl. the
             * firchar picker's close rebuild), so showing the NOS marker here
             * keeps the row truthful - the same convention as the shipped
             * picker-NOS entry. */
            if (firchar_state() != 0) {
                if (nlabel < 5) L("row 1 label: firchar engaged - showing the NOS route marker");
                text = u"NOS";
            } else {
                text = label_of[v];
            }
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
    if (posix_spawn(&pid, "/bin/sh", NULL, &at, argv, envp) == 0) {
        pid_t rc;
        /* VER 52 (the pre-flash review): loop ONLY on EINTR - the old
         * `while (waitpid() < 0);` spun forever on ECHILD (SIGCHLD
         * ignored/reaped elsewhere hung the calling thread for good). */
        do { rc = waitpid(pid, &st, 0); } while (rc < 0 && errno == EINTR);
        posix_spawnattr_destroy(&at);
        if (rc < 0) return -1;
        /* VER 52: DECODE the status - callers now branch on it (the cave
         * cset failing must fail the apply; the old raw waitpid status
         * made every check meaningless).  A signal death reports 128+sig,
         * the shell convention. */
        if (WIFEXITED(st)) return WEXITSTATUS(st);
        if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
        return -1;
    }
    posix_spawnattr_destroy(&at);
    return -1;
}

#define MIXER "name='ES9038_PRO Digital Filter'"
#define MIXER_DPLL "name='ES9038_PRO Set Dpll'"
#ifndef TESTNODE   /* test seam: the scale harness redirects the chip node */
#define TESTNODE "/sys/devices/platform/jz-i2c.1/i2c-1/1-0048/es9038_test"
#endif
#ifndef IRQFILE    /* test seam: the harness feeds fixture irq tables */
#define IRQFILE "/proc/interrupts"
#endif

/* 206r3 (§29.12): the boot reapply's failed-verify retry budget - the
 * 206r2 loop retried for 24 h (and, with the zero-padding verify bug,
 * actually did).  Each retry costs one upload cycle (~2-6 s of mute)
 * at an audio edge, so 5 bounds a broken-verify session to ~1 min of
 * annoyance instead of a day of it.  A test seam for the harness. */
#ifndef FIR_REAPPLY_MAX
#define FIR_REAPPLY_MAX 5
#endif

/* ---------------- dps-l2-rea settings v1 (spec §2.3/§2.4/§2.5) ----------------
 * Rows 10..13 state helpers.  All state files live in /data/.dpsmod and hold the
 * DISPLAYED value; an absent file means the DISPLAYED image default
 * (dpll 15, jitter Off, dither Off, THD Off - composing to reg13 0xC0).
 * The files are written only when the user picks (spec §0), and since VER 52
 * the boot reapply ASSERTS the displayed defaults into the driver cache on
 * every fresh boot (the shipped kernels' raw cache defaults are the A2l set
 * - reg12 0x1A, reg13 0xE0 - so absent files can no longer mean "leave the
 * A2l values live while the rows claim stock"; see boot_audio_apply). */
static const char *const iir_khz[4] = { "47.44", "50", "60", "70" };

static int flag_state(const char *path, int dflt)
{
    int v = dflt;
    FILE *f = fopen(path, "r");
    if (f) { if (fscanf(f, "%d", &v) != 1) v = dflt; fclose(f); }
    return v == 0 ? 0 : 1;
}

/* /data/.dpsmod/dpll: decimal 0..15, absent = 15 (the DISPLAYED stock default) */
static int dpll_state(void)
{
    /* 206r3 (§29.12): absent-file default 1 -> 15 (the stock V1.3 cache,
     * reg 12 = 0xFA).  1 was the A2l mitigation era's default; the row
     * must DISPLAY what the un-touched chip actually is when no pick
     * exists.  VER 52 (§29.13) closed the loop: the boot reapply now
     * ASSERTS this default at t+6 too, so the displayed value and the
     * driver cache agree from the first stream on.  */
    int v = 15;
    FILE *f = fopen(MODDIR "/dpll", "r");
    if (f) { if (fscanf(f, "%d", &v) != 1) v = 15; fclose(f); }
    if (v < 0 || v > 15) v = 15;
    return v;
}

/* compose the full reg-13 byte and push it through es9038_test; the kernel
 * MERGE13 cave folds [7:5] verbatim into the reg cache and preserves [4:0].
 * reg-13 polarity (datasheet, report §V26): bit7 set = dither OFF,
 * bit6 set = THD compensation OFF, bit5 set = jitter eliminator ON. */
#define MOD13_JIT  MODDIR "/jit"
#define MOD13_DITH MODDIR "/dith"
#define MOD13_THD  MODDIR "/thd"
/* VER 54 (the third review round, issue 5): the pattern apply RETURNS its
 * real status so the row worker commits its state file only when the
 * pattern actually landed (a failed/NACKing write no longer leaves the row
 * claiming a value the chip/driver cache never got).  reg13_apply_pattern
 * takes the COMPOSED byte: the worker composes its NEW value with the other
 * rows' saved state - applying first and committing after must not land
 * the PREVIOUS pattern on the happy path. */
static int reg13_apply_pattern(int b)
{
    FILE *f = fopen(TESTNODE, "w");
    if (f) { fprintf(f, "13 0x%X", b); fclose(f); return 0; }
    L("reg13: es9038_test open FAILED - pattern 0x%X not applied", b);
    return -1;
}
static int reg13_apply(void)
{
    /* 206r3 (§29.12): the jit absent-file default 1 -> 0 - the stock reg 13
     * is 0xC0 (all three off); the row must display Off and the recipe must
     * not set the 0x20 bit when the user has never touched the row. */
    int jit  = flag_state(MOD13_JIT, 0);
    int dith = flag_state(MOD13_DITH, 0);
    int thd  = flag_state(MOD13_THD, 0);
    return reg13_apply_pattern((dith ? 0 : 0x80) | (thd ? 0 : 0x40) | (jit ? 0x20 : 0));
}
static int  dpll_cur(void);                    /* defined with the picker instances */
static void dpll_picker_case_worker(void);    /* idem */
static int  iir_state(void);
static void iir_apply(int v);
static int  firchar_state(void);               /* build 206: defined with the FIR block */
static void firchar_write(int v);              /* VER 53: the boot give-up resets the state */
static int  fir_apply_only(int v);             /* 206r3: the apply without the state write */
static void fir_apply(int v);
static void df_shape_reconcile(void);          /* VER 53: the boot give-up re-asserts the saved shape */
static void fir_failed_reconcile(int prev);    /* VER 54: the state-aware variant - a failed pick/tick */
static int  nos_engage_script(void);           /* VER 53: NOS without the kernel cave (the gated-table fallback) */
static void fir_kmem_gate_load(void);          /* VER 54: the persistent gate's boot read */
/* VER 52 (the pre-flash review): every path that can fire the NOS cave or
 * touch the kernel table serializes on fir_mx - the UI pick (fir_apply),
 * the boot reapply (fir_reapply_tick), the Digital Filter pick's cset
 * (filt_apply, whose value-7 NOS entry fires the cave), and the boot
 * reapply's saved-filter cset (boot_audio_apply).  Without it two appliers
 * can interleave a 512-byte table swap with a cave upload (a mixed table
 * engaged, both "succeed", and the reg-37 verify cannot see WHICH table
 * is in the RAM).  Lock ordering note (VER 53, the second review round):
 * lmx (the log mutex, taken by L()) MAY be nested UNDER fir_mx - every
 * L() call inside a fir_mx section does that - so the reverse order is
 * FORBIDDEN: never take fir_mx while holding lmx (the boot cget block is
 * the one place that could: it releases lmx before the fir_mx section). */
static pthread_mutex_t fir_mx = PTHREAD_MUTEX_INITIALIZER;
/* VER 53 (the second review round): the kernel-table route's dirty
 * latch - set when a swap left the kernel table in an unknown state
 * (a partial write whose unity repair failed, or a failed post-cset
 * restore).  A latched route is a persistent STATE, not a life
 * sentence: every apply re-attempts one VERIFIED repair (write unity,
 * read back, memcmp) and un-latches on success, and while latched every
 * `cset 8` path is redirected away from the kernel cave (the cave would
 * upload the unknown table as "NOS") - the raw script engages NOS
 * instead, or the rails-down boot cset is skipped with a log (the
 * audio-edge retry is the 207 work item).  Defined up here:
 * boot_audio_apply reads it long before the route block. */
static int fir_kmem_dead;
/* VER 54 (the third review round): the gate's CAUSE.  1 = DIRTY: our own
 * swap broke the table mid-way (a partial write, a failed restore) - the
 * kernel is known-patched (we wrote to it), so the read-verified unity
 * repair is legitimate and self-heals.  0 = UNTRUSTED: an identity
 * refusal or a /dev/mem read failure latched the gate - the table may be
 * a STOCK kernel's rodata, so it is NEVER written; every apply re-checks
 * it READ-ONLY (a reboot/reflash resets the kernel table from the image,
 * and the persisted gate must clear when the table is ours again).
 * Both arms persist to /data/.dpsmod/kmemgate so the gate survives a
 * player crash/restart (see fir_kmem_latch / fir_kmem_gate_load). */
static int fir_kmem_repairable;
/* 206r2: any audio DMA activity?  /proc/interrupts lines carrying
 * the codec/AIC action names (the same device-proven signal scrobbled's
 * playback detector rides - "jz-asoc-aic" / "pdma_desc").  The sum is a
 * monotonic counter; only its edge matters. */
static unsigned long audio_irq_sum(void)
{
    FILE *f = fopen(IRQFILE, "r");
    char line[256];
    unsigned long sum = 0;
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        if (!strstr(line, "pdma_desc") && !strstr(line, "jz-asoc-aic")) continue;
        for (const char *p = line; *p; ) {
            if (*p >= '0' && *p <= '9') {
                unsigned long v = 0;
                while (*p >= '0' && *p <= '9') { v = v * 10 + (unsigned long)(*p - '0'); p++; }
                sum += v;                     /* the fixed irq number rides along - harmless */
            } else p++;
        }
    }
    fclose(f);
    return sum;
}

/* 206r2: verify a FIR engagement through the single-field readback
 * (§16.6): reg 37 must answer with the engaged value 0x05.  sh() cannot
 * capture stdout, so the dmesg line lands in a state file.  The command
 * always REWRITES the file - a stale readback can never confirm (a NACK
 * read produces an empty/garbage line and the parse comes up empty).
 * 206r3 (§29.12, the 206r2 device session): the kernel prints the value
 * %x-style with NO zero padding ("es9038_i2c_read  index:37,data:0x5" -
 * 0x0 when disengaged), so the 206r2 literal-substring "data:0x05"
 * could never match and the boot reapply retried forever.  Parse the
 * hex value after "data:0x" instead - padding-independent. */
/* VER 53 (the second review round): the same two-pass freshness check for
 * ANY expected reg-37 value - Standard's disengage must be verified too
 * (reg37 == 0), not just an engagement.  The false-negative direction of
 * the line-count compare (a dmesg ring wrap dropping old index:37 lines
 * between our two reads) only costs a retry at the next audio edge; a
 * false POSITIVE (a stale line confirming a dead apply) is what the count
 * check prevents - the safe asymmetry, documented in §29.13. */
static int fir_verify_reg37(int want)
{
    /* VER 52 (the pre-flash review): the TWO-PASS count check.  The old
     * single `dmesg | grep | tail -n 1` could confirm off a STALE ring
     * line whenever the fresh read NACKs and printks nothing (a pick
     * taken while the codec rails are down, with a previous engagement
     * still in the ring).  Now the readback only counts when the line
     * COUNT grows across our own `echo 37` read - a silent NACK can
     * never be confirmed by history.  Callers hold fir_mx, so two
     * verifiers can never interleave their counts. */
    sh("dmesg | grep -a 'index:37' > " MODDIR "/fir37");
    int pre = 0;
    {
        FILE *pf = fopen(MODDIR "/fir37", "r");
        if (pf) { int ch; while ((ch = fgetc(pf)) != EOF) if (ch == '\n') pre++; fclose(pf); }
    }
    sh("echo 37 > " TESTNODE "; dmesg | grep -a 'index:37' > " MODDIR "/fir37");
    char last[256] = {0};
    int post = 0;
    {
        FILE *rf = fopen(MODDIR "/fir37", "r");
        if (rf) {
            char line[256];
            while (fgets(line, sizeof line, rf)) {          /* index:37 lines are short - no split risk */
                post++;
                snprintf(last, sizeof last, "%s", line);
            }
            fclose(rf);
        }
    }
    if (post <= pre) {
        L("reapply: firchar apply not confirmed (no fresh index:37 readback line) - retry at the next edge");
        return 0;
    }
    /* only the LAST line is ours (the kernel prints the value %x-style
     * with NO zero padding, §29.12) */
    const char *dv = strstr(last, "data:0x");
    if (dv) {
        long val = strtol(dv + 7, NULL, 16);   /* "data:0x" is 7 chars */
        if (val == want) return 1;
    }
    L("reapply: firchar reg37 %x not confirmed yet (%.40s) - retry at the next edge", want, last);
    return 0;
}

static int fir_verify_engaged(void)
{
    return fir_verify_reg37(0x05);
}

/* 206r2 (§29.9): one wait/apply/verify round of the FIR boot reapply.
 * base = the last-seen audio irq sum; returns 1 when the engagement is
 * verified, 0 = keep waiting.  Extracted from reapply() so the harness
 * can drive the state machine tick by tick against fixture irq tables
 * and the fake es9038 driver.
 * 206r3 (§29.12): the tick applies through fir_apply_only - the 206r2
 * loop called the full fir_apply, whose firchar_write() re-wrote the
 * BOOT-TIME value into the state file on every cycle, actively
 * reverting the user's in-menu picks mid-playback.  The tick must
 * never touch the state file; the loop's own re-read is the single
 * source of truth. */
static int fir_reapply_tick(int fv, unsigned long *base)
{
    unsigned long s = audio_irq_sum();
    if (s == *base) return 0;                   /* no new activity */
    *base = s;
    usleep(500 * 1000);        /* let resume_es9038_pro_status's re-sync land */
    /* VER 53 (the second review round): the state re-read AND the apply
     * AND the verify all happen under fir_mx now.  VER 52 checked the
     * state before taking the lock, leaving the exact window the check
     * was meant to close (a pick writing state + applying between the
     * check and the lock was stomped by the stale fv apply below), and
     * it also discarded fir_apply_only()'s return.  Return 2 = "state
     * moved" (the caller re-reads, nothing counted); 1 = verified; 0 =
     * not confirmed yet (counts against the retry budget). */
    pthread_mutex_lock(&fir_mx);
    if (firchar_state() != fv) {
        pthread_mutex_unlock(&fir_mx);
        L("reapply: firchar moved during the resume wait - abandoning this apply");
        return 2;
    }
    int rc = fir_apply_only(fv);
    if (rc != 0) {
        /* VER 54 (the third review round, issue 2): reconcile the failed
         * edge NOW, under the SAME lock hold, not only at give-up.  The
         * old code released fir_mx and returned - a session with ONE
         * failed edge followed by a pause (no further audio activity for
         * 24 h of polling) left all eight volumes raw-muted (a script
         * that died mid-mute) or the cache shape bits cleared (a cave
         * cset that NACKed) while the row kept claiming the character.
         * rc == -2 means something RAN on the chip; the state-aware
         * reconcile decides what the chip actually holds.  rc == -1 =
         * nothing reached the chip at all - nothing to reconcile. */
        if (rc == -2) fir_failed_reconcile(fv);
        pthread_mutex_unlock(&fir_mx);
        L("reapply: the apply FAILED (rc %d)%s - retry at the next edge",
          rc, rc == -2 ? " - the shape/volumes reconciled under the lock" : "");
        return 0;
    }
    int ok = fir_verify_engaged();
    pthread_mutex_unlock(&fir_mx);
    return ok;
}

/* 206r3 (§29.12): the reapply loop's per-second decision, extracted so the
 * harness can drive the wait/adopt/cancel/budget state machine tick by tick
 * (the same reason fir_reapply_tick exists).  *cur is the loop's adopted
 * character - re-read from the state file on EVERY call, so a FIR pick
 * mid-wait or the Digital Filter pick's firchar reset (filt_apply) always
 * wins over the boot-time value.  *fails counts unverified applies (quiet
 * seconds cost nothing).  Returns 1 = engaged (done), 0 = keep waiting,
 * -1 = stop (Standard was picked, or the retry budget is spent). */
static int fir_reapply_step(int *cur, unsigned long *base, int *fails)
{
    int st = firchar_state();
    if (st == 0) { L("reapply: firchar -> Standard - the boot apply is cancelled"); return -1; }
    if (st != *cur) {
        L("reapply: firchar state -> %d (adopting)", st);
        *cur = st;
        *base = audio_irq_sum();      /* skip the in-flight edge */
        /* VER 54 (the third review round, issue 5): the retry budget is
         * the FAILED CHARACTER's, not the loop's - without this reset a
         * newly picked character inherited the four failures of the one
         * it replaced and got a single unverified attempt before the
         * give-up. */
        *fails = 0;
    }
    unsigned long b0 = *base;
    int rc = fir_reapply_tick(*cur, base);
    if (rc == 1) return 1;
    if (rc == 2) return 0;          /* VER 52: the state moved mid-tick - the next step re-reads and adopts */
    if (*base != b0 && ++*fails >= FIR_REAPPLY_MAX) {
        pthread_mutex_lock(&fir_mx);
        /* VER 54 (the third review round, issue 5): re-read the state
         * UNDER the lock before stomping it.  A pick that landed between
         * the last failed tick and this give-up applied itself (fir_apply
         * is its own transaction) - reconciling to the saved shape and
         * writing firchar=0 would disengage a correctly engaged newer
         * pick.  The pick owns the chip; the loop keeps waiting and
         * adopts it on the next step. */
        int now = firchar_state();
        if (now != *cur) {
            pthread_mutex_unlock(&fir_mx);
            L("reapply: firchar -> %d before the give-up - a newer pick owns the chip; no reconcile, no reset (the loop adopts it)", now);
            return 0;
        }
        /* VER 53 (the second review round): the give-up must not leave
         * the row claiming a character the chip never played - repeated
         * failed applies can also have cleared the cache's shape bits
         * (a cave cset ran per attempt), so re-assert the saved DF shape
         * and drop the state back to Standard.  A later pick applies
         * normally. */
        df_shape_reconcile();
        firchar_write(0);
        pthread_mutex_unlock(&fir_mx);
        L("reapply: firchar %d - %d unverified applies, giving up: the saved DF shape re-asserted, the row back to Standard (re-pick to retry)",
          *cur, *fails);
        return -1;
    }
    return 0;
}

/* VER 52 (the pre-flash review): the boot audio assert, extracted from
 * reapply() so the harness can drive it directly against the fake chip.
 * v = the saved Digital Filter index (data 33) or -1 = out of range /
 * unreadable (ONLY the filter cset is skipped - the old code aborted the
 * whole boot reapply, leaving IIR/DPLL/reg-13/FIR unapplied too).
 * The fresh-boot contract fix: DPLL and the reg-13 pattern are now asserted
 * UNCONDITIONALLY with the displayed defaults when no pick exists.  The
 * shipped kernels' driver-cache defaults are the A2l set (patch hunk 9:
 * reg12 0x1A = DPLL 1, reg13 0xE0 = jitter eliminator ON - tuned by ear in
 * the §V21 rounds), while the 206r3 UI displays the stock defaults
 * (DPLL 15, JET Off).  The old "apply only when picked" meant a fresh
 * flash / factory-reset boot ran the chip at the A2l values with the rows
 * claiming stock - the rows must never lie, so whatever they DISPLAY is
 * what gets asserted into the driver cache at boot (the codec rails are
 * still down at t+6: both land through the cache and ride the first
 * stream's resume burst, exactly like the IIR merge always has). */
static void boot_audio_apply(int v)
{
    char cmd[160];
    if (v >= 0 && v < NFILT) {
        if (dlog) {
            snprintf(cmd, sizeof cmd, "amixer cget " MIXER " 2>&1 | grep ': values=' >> " MODDIR "/dpsmod.log");
            L("reapply: saved filter %d -> mixer %d; mixer before:", v, mixer_of[v]);
            uint32_t t0 = now_ms();
            pthread_mutex_lock(&lmx); fflush(dlog);
            int cst = sh(cmd);
            pthread_mutex_unlock(&lmx);
            L("reapply: amixer cget status %d (%u ms)", cst, now_ms() - t0);
        }
        snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER " %d", mixer_of[v]);
        pthread_mutex_lock(&fir_mx);   /* serialize with FIR applies - value 8 fires the cave */
        /* VER 53 (the second review round, F8): re-check the firchar state
         * UNDER THE LOCK right before the cset.  A FIR character picked in
         * the first 6 s would be disengaged by this saved-shape cset (every
         * stock shape path runs the FIR-disable branch) - the early pick
         * wins, the reapply loop owns the chip, and the saved filter rides
         * the next stream from the driver cache anyway.
         * VER 54 (the third review round, issue 5): re-read data33 under
         * the lock too.  reapply() read it BEFORE this function locked, so
         * a Digital Filter pick that committed data33 in that window
         * (filt_apply runs its own cset under the same lock) was
         * overwritten by the STALE saved cset here - the guard checked
         * only firchar and missed a pure DF pick.  Any change skips the
         * cset: the pick already applied it. */
        int fv = firchar_state();
        int vnow = orig_get ? orig_get(33) : v;
        uint32_t t0 = now_ms();
        int st;
        if (vnow != v) {
            st = -1;
            L("reapply: the saved Digital Filter moved (%d -> %d) before the cset - skipped (the pick already applied it)", v, vnow);
        } else if (fv != 0) {
            st = -1;
            L("reapply: a FIR character (%d) was picked before t+6 - the saved-filter cset skipped (the early pick wins)", fv);
        } else if (v == 7 && fir_kmem_dead) {
            st = -1;
            L("reapply: saved filter NOS but the kernel table is gated - the boot NOS cset skipped (raw writes cannot land at rails-down); re-pick NOS during playback (the audio-edge retry is the 207 work item)");
        } else {
            st = sh(cmd);
        }
        pthread_mutex_unlock(&fir_mx);
        if (st != 0) L("reapply: WARNING - the saved filter %d cset status %d (the row may disagree until the next pick)", v, st);
        L("reapply: saved filter %d -> mixer %d applied (status %d, %u ms)",
          v, mixer_of[v], st, now_ms() - t0);
    } else {
        L("reapply: saved filter %d out of range - the filter cset skipped (the other rows still apply)", v);
    }
    /* dps-l2-rea: re-apply the saved IIR bandwidth through the es9038_test
     * reg-7 merge (kernel patch 0b folds the bits into the cache; the chip
     * itself picks it up at the first powered stream start) */
    int iv = iir_state();
    iir_apply(iv);
    L("reapply: iir %d (%s kHz) applied via es9038_test", iv, iir_khz[iv]);
    /* the fresh-boot contract: dpll_state() carries the absent-file default
     * (15 = the stock cache value 0xFA), so absent = asserted stock - and a
     * corrupt file now clamps to the same value the ROW displays (the old
     * local parse defaulted it to 1: hardware and UI disagreed forever) */
    int dv = dpll_state();
    snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER_DPLL " %d", dv);
    int st = sh(cmd);
    L("reapply: dpll %d asserted at boot (status %d)", dv, st);
    /* the same for reg 13: reg13_apply() composes the displayed pattern
     * (absent = 0xC0, all three off - the stock value).  VER 54: the
     * status is logged so a failed assert is visible in the boot log. */
    int rs13 = reg13_apply();
    L("reapply: reg13 pattern asserted at boot (status %d)", rs13);
}

static void *reapply(void *arg)
{
    (void)arg;
    sleep(6);
    int v = orig_get(33);                      /* plain read of the loaded sysdata struct */
    boot_audio_apply((v < 0 || v >= NFILT) ? -1 : v);
    /* build 206: the FIR personality boot reapply (fir_personality_spec §5) -
     * only when the user has picked one (absent file = Standard = the chip's
     * power-on state, nothing to do).  Runs the same script path as a pick,
     * mutes included - harmless at boot (no audio yet).  Suspend/resume
     * volatility is unprobed: after a resume the chip falls back to the
     * built-in shape until the next cold boot or re-pick. */
    /* 206r3 (§29.12, the 206r2 device session): the loop now (a) re-reads
     * firchar_state() EVERY second (the 206r2 loop held its boot-time
     * snapshot, so a FIR pick mid-wait or the Digital Filter pick's
     * firchar reset was stomped at the next audio edge - Standard cancels
     * the boot apply outright); (b) bounds its failed-verify retries at
     * FIR_REAPPLY_MAX - the 206r2 zero-padding verify bug meant the loop
     * re-applied the stale character every ~10 s of playback for the full
     * 24 h budget.  On give-up the last apply stays engaged and coherent -
     * only the confirmation is missing.  Both live in fir_reapply_step so
     * the harness drives them tick by tick. */
    {
        int fv = firchar_state();
        if (fv > 0) {
            /* 206r2 (§29.9, round 5): the codec rails power up only at the
             * first stream ("its I2C only ACKs once playback has begun"),
             * so the old t+6 one-shot upload NACKed silently unless
             * playback had already started - the owner's "sometimes the
             * character applies a couple of seconds into the track" was
             * exactly that lottery, and when playback started later the
             * character silently never engaged at all.  Wait for audio
             * DMA activity (the same /proc/interrupts signal scrobbled
             * rides), let the stream-start register re-sync land, then
             * apply - verified through the reg-37 readback, retried at
             * the next activity edge if the chip was not reachable yet.
             * The engagement is audible on the first track (a
             * RAM-volatile FIR has no other userspace route; the
             * kernel-NOS reapply at t+6 has the same property), but it
             * is now reliable on every boot. */
            unsigned long base = audio_irq_sum();
            int engaged = 0, fails = 0;
            L("reapply: firchar %d - waiting for the codec rails (audio DMA irq sum %lu)", fv, base);
            for (long t = 0; !engaged && t < 24L * 3600; t++) {  /* <= 24 h of 1 s polls */
                sleep(1);
                int rc = fir_reapply_step(&fv, &base, &fails);
                if (rc > 0) engaged = 1;
                else if (rc < 0) break;
            }
            if (engaged) L("reapply: firchar %d engaged (reg37 readback ok)", fv);
        }
    }
#if !DPSMOD_FINAL
    /* dps-l2-rea v13 proof (HBC2500-forced kernel): harvest the first-stream
     * companion-chip choreography from dmesg.  The program_ram attempts fire
     * when playback starts; sample dmesg at ~+56/106/156 s and mirror the log
     * to the card every round so the evidence lands on the SD without a
     * second boot.  Expected on the proof kernel: 'hbc3000 id code:0x...'
     * answers, 'id code error' x3, the power cycles, NO 'user code ok', and
     * afterwards the 2500 lane's rate sets - or silence, which is itself the
     * answer (the board cannot clock the DAC from the 2500 alone). */
    for (int round = 1; round <= 3; round++) {
        sleep(50);
        L("v13 proof: HBC dmesg harvest round %d:", round);
        sh("dmesg | grep -aiE 'hbc|id code|user code|samplerate' >> " MODDIR "/dpsmod.log");
        sh("cp " MODDIR "/*.log " SDMODDIR "/ 2>/dev/null; sync");
        L("v13 proof: HBC dmesg harvest round %d end", round);
    }
#endif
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

/* ---------------- dps-l2-rea v11: the IIR Bandwidth row ----------------
 * Framework map (Ghidra pass over hiby_player, full write-up in the report):
 *   - the play-settings screen is built by FUN_004a7020 from the widget table
 *     at 0x701260; it creates the listview (class 5) and installs
 *     lv+0x98 = 0x4a5c00 (the row-create dispatcher).  The dispatcher is safe
 *     for ANY row: rows < 9 get their per-row widget jumptable, rows >= 9
 *     take the generic NULL-guarded path (viewgroup + title textview fed by
 *     adapter->m0x2c(row)) - a 10th row renders as soon as m0x2c(9) works.
 *   - EVERY count consumer (refresh 0x47cfe0, select 0x47d560 / 0x47e060,
 *     wheel 0x47d7c0 / 0x47e320, knob set_next/prev_select_index, tr_count
 *     at 0x47d380) reads the adapter live:  if (lv->0x7c < 0) adapter->m0x30()
 *     else lv->0x80 - and nothing in this cluster ever writes 0x7c/0x80, so
 *     the adapter is ALWAYS live.  One poke of the adapter's +0x30 slot
 *     makes every consumer see 10 rows (create loop, scroll, selection).
 *   - the click handler 0x4a6600 dispatches table[lv->0x74] (the SELECTION)
 *     from the case table at 0x695274, bound < 8.  v10's crash root cause:
 *     row_init filled patch slots [17]/[18] with the lui/ori, but the
 *     dispatch entries live at [16]/[17] and [18] is the sll s0,s0,2 - the
 *     ori overwrote the sll, the row index was never scaled by 4, and the
 *     very first click of an odd row died on an unaligned table load.
 *     v11 fills [16]/[17] and leaves [18] alone; the case-table copy at
 *     0x695274 was always correct.
 *   - the row-9 click: bound < 10, our table [0..7] = the stock row cases,
 *     [8] = the stock return-0 epilogue, [9] = the trampoline -> the worker
 *     below (toggle, amixer cset 9/10 -> the kernel cave folds ONLY the iir
 *     bits into reg 7 with the full stock volume discipline, then the row
 *     title updates).
 *   - the boot re-apply (es9038_test write) uses the MERGE cave, which now
 *     replays the i2c client load its entry patch used to destroy (v10.1
 *     killed the reapply thread on every boot with a garbage client).
 * Also: the displayed firmware version "EV1.3" is rebranded to 2.0.3.
 */
#define GP_APP      0x772060u           /* hiby_player gp (non-PIE) */
#define TR_CREATE_OBJ 0x45b240          /* lg_create_object */
#define TR_VGROUP_STR 0x6815c8          /* "lg_viewgroup" */
#define TR_GET_CHILD  0x4769a0          /* lg_viewgroup_get_child_view */
#define TR_STK_CASES  0x695274          /* the stock click case table: table[row] */
#define TR_EXIT_STUB  0x4a6688          /* the click handler's return-0 epilogue */

typedef void *(*tr_create_obj_t)(int cls, const void *name);
typedef void *(*tr_getchild_t)(void *vg, int idx);
typedef int  (*tr_vmethod_t)(void *obj, int arg);

static volatile int tr_cur_row = -1;
static void *tr_row_vg[16];             /* created row viewgroups */
static void *tr_lv;                     /* the play-settings listview (tr_count) */
static volatile int tr_enter_down;      /* v11.16: app-facing ENTER held down (raw KEY_ENTER value > 0);
                                           set by the keymap read() wrapper a moment before the framework
                                           translates and delivers the key, read by the LV pass-through */
static const char16_t iir_lbl[4][26] = {   /* settings v1 §2.1: 4 states (was 2) */
    u"IIR Bandwidth: 47.44 kHz",
    u"IIR Bandwidth: 50 kHz",
    u"IIR Bandwidth: 60 kHz",
    u"IIR Bandwidth: 70 kHz",
};
extern void iir_case_entry(void);
__asm__(
    ".set noreorder\n"
    ".globl iir_case_entry\n"
    "iir_case_entry:\n"
    "lui  $t9, 0\n"                     /* patched at init: %hi(iir_case_worker) */
    "ori  $t9, $t9, 0\n"                /* patched at init: %lo(iir_case_worker) */
    "jalr $t9\n"
    "nop\n"
    "lui  $t9, 0\n"                     /* patched at init: %hi(0x4a6688 exit) */
    "ori  $t9, $t9, 0\n"                /* patched at init: %lo(0x4a6688 exit) */
    "jr   $t9\n"
    "nop\n"
    ".set reorder\n"
);

static int iir_state(void)
{
    /* 206r3 (§29.12): absent-file default 0 -> 1 (50 kHz, the STOCK V1.3
     * image value, reg 7 = 0x42).  206r2 defaulted the row to 47.44 and
     * the boot reapply forced it - the mod author's "V1.1 sound" - so a
     * factory reset or a fresh flash landed OFF the stock default.  With
     * dflt 1 the unconditional boot reg-7 merge moves the kernel's
     * patch-0 cache (0x40) to 0x42 exactly when no user pick exists. */
    int v = 1;
    FILE *f = fopen(MODDIR "/iir", "r");
    if (f) { if (fscanf(f, "%d", &v) != 1) v = 1; fclose(f); if ((unsigned)v > 3) v = 1; }
    return v;   /* settings v1 §2.1: 0..3; old 0/1 state files stay valid */
}

/* boot re-apply path: fold the saved IIR into the driver's reg-7 cache via
 * the es9038_test reg-7 merge (kernel MERGE cave; the chip picks it up at
 * the first powered stream start). */
static void iir_apply(int v)
{
    FILE *f = fopen(TESTNODE, "w");
    if (f) { fprintf(f, "7 %d", v << 1); fclose(f); }   /* settings v1 §2.1: 0/2/4/6 */
    else L("IIR: es9038_test open FAILED - reg-7 merge not applied");
}

/* the row-9 toggle worker: toggle the saved state, push it through the mixer
 * value 9/10 (the kernel IIRAPPLY cave: ONLY the iir bits change, with the
 * full stock save-volumes/mute/~200ms/write/restore discipline), then show
 * the new state as the row title.  Runs on the click thread like every
 * stock case - the ~0.5 s amixer cost is the same as a filter change.
 * v11.1: debounced - one tap must toggle exactly once even if the framework
 * double-calls (our touch listener + the interceptor's case). */
static void iir_case_worker(void)
{
    L("IIR: worker entered (state=%d)", iir_state());
    static uint32_t last_toggle;
    uint32_t now = now_ms();
    if (now - last_toggle < 300) return;
    last_toggle = now;
    int v = (iir_state() + 1) & 3;              /* settings v1 §2.1: cycle 0->1->2->3->0 */
    /* VER 54 (the third review round, issue 5): apply FIRST, commit the
     * state file and the title only on success - a failed/NACKing cset no
     * longer leaves the row claiming a bandwidth the chip never got (the
     * review's coherence rule: the row claims what plays). */
    char cmd[128];
    snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER " %d", 9 + v);
    uint32_t t0 = now_ms();
    int st = sh(cmd);
    if (st != 0) {
        L("IIR: row click -> %s kHz FAILED (cset status %d) - the state file and the title keep %s kHz",
          iir_khz[v], st, iir_khz[iir_state()]);
        return;
    }
    FILE *f = fopen(MODDIR "/iir", "w");
    if (f) { fprintf(f, "%d\n", v); fclose(f); }
    L("IIR: row click -> %s kHz (cset %u ms, status %d)", iir_khz[v], now_ms() - t0, st);
    if (orig_tv && tr_row_vg[9]) {
        void *tv = ((tr_getchild_t)TR_GET_CHILD)(tr_row_vg[9], 0);
        if (tv) orig_tv(tv, 3, iir_lbl[v], 1);
    }
    /* v11.17: silicon proof.  The driver's es9038_test single-arg form is a
     * LIVE register read (report §16.6): `echo 7 > ...` printks
     * `es9038_i2c_read  index:7,data:0xNN` to dmesg - the read path is
     * outside every kernel cave.  §16.7's verified table on this unit:
     * reg 7 = 0x42 = shape 2 + iir_bw 1 (50 kHz), 0x40 = iir_bw 0
     * (47.44 kHz), and bit 0 only ever flips inside the stop-mute RMWs
     * (0x41/0x43).  The chip answers only with the rails up - so this is
     * meaningful during playback; a NACK window while paused says so too.
     * dlog is O_APPEND, so the child's >> lands after the flushed marker
     * and the parent's next line lands after the child's (the reapply
     * cget harvest has run this way since v11.4). */
#if !DPSMOD_FINAL
    L("IIR: reg7 readback window (expect data:0x%02x/0x%02x):",
      0x40 | (v << 1), 0x41 | (v << 1));
    sh("echo 7 > " TESTNODE ";dmesg | tail -n 5 >> " MODDIR "/dpsmod.log");
    L("IIR: reg7 readback window end");
#endif
}

/* v11.1: the framework routes a tap to the deepest view with a touch
 * listener (view->0x58, what lg_view_set_touch_listen 0x4764a0 sets).  The
 * stock rows get theirs through the framework's own row attach; the
 * dispatcher's generic path (rows >= 9) leaves the view WITHOUT one, so
 * taps on row 9 never reached anything (v11 log: the row renders, the
 * title is ours, but no "IIR: row click" line).  Give row 9's viewgroup
 * OUR listener directly from tr_create: the tap calls the worker, no
 * selection/interceptor/node-store involvement at all. */
static void row9_touch(void *view, int a, int b, int c)
{
    (void)view; (void)a; (void)b; (void)c;
    iir_case_worker();
}

/* ---------------- dps-l2-rea settings v1 (spec §2.3/§2.4): rows 10..13 --------
 * Row 10 DPLL Bandwidth (picker {15,10,5,1,Off} -> amixer 'ES9038_PRO Set
 * Dpll', kernel H3 accepts 0, H4 gives the readback), rows 11..13 the three
 * reg-13 cycle rows (Jitter Eliminator / Dither / THD Compensation), applied
 * through es9038_test as one composed [7:5] byte (kernel H2 MERGE13 folds
 * them into the reg cache; the image default 0xE0 = jitter On, dither Off,
 * THD Off composes from the absent-file defaults above). */

static const int dpll_val[5] = { 15, 10, 5, 1, 0 };
static const char16_t *const dpll_entry_lbl[5] = {      /* the picker list */
    u"DPLL 15", u"DPLL 10", u"DPLL 5", u"DPLL 1", u"DPLL Off",
};
static const char16_t *const dpll_row_lbl[5] = {        /* the settings row title */
    u"DPLL Bandwidth: 15", u"DPLL Bandwidth: 10", u"DPLL Bandwidth: 5",
    u"DPLL Bandwidth: 1", u"DPLL Bandwidth: Off",
};
static const char16_t *const jit_lbl[2]  = { u"Jitter Eliminator: Off", u"Jitter Eliminator: On" };
static const char16_t *const dith_lbl[2] = { u"Dither: Off",              u"Dither: On" };
static const char16_t *const thd_lbl[2]  = { u"THD Compensation: Off",    u"THD Compensation: On" };

/* ---------------- build 206: row 14 Filter Character (report §26.3/§29.8) ----
 * The ES9038PRO's programmable oversampling FIR (the same machinery the
 * shipped NOS entry rides) with OUR designed kernels, pushed from userspace:
 * the vendor loader sequence (Audio_Filter_stage1/stage2, Audio_FIR_Init,
 * decoded verbatim from the 205p1 kernel) replicated byte-for-byte through the
 * es9038_test raw-write channel - no kernel patches, no cave code.  The
 * 206r4 route (§29.13) instead hands the whole upload to the kernel's own
 * NOS cave: our stage-1 table is swapped into the kernel's rodata table
 * via /dev/mem and `amixer cset ... 8` runs the cave (kernel-speed upload
 * + the full all-eight-reg setter mute + shape-000 engage); the test-node
 * script below remains for Standard's disengage and as the automatic
 * fallback when /dev/mem cannot be written.  The fallback script's mute
 * is ALL EIGHT volume regs (16-23 <- 0xFF, restored by the closing cset's
 * cave from the driver cache - the round-7 probe + the completed setter
 * disassembly; the raw writes never touch the cache, so the cave's
 * save/restore is the deterministic volume path; the dmesg readback
 * alternative stays unprobed and unused).
 *
 * Menu (safe six, per the owner's 206 pick; the probe-gated zoh8/apod_long
 * stay out until a probe round passes - spec §2 of fir_personality_spec.md):
 *   0 Standard   - reg37 0x00 (raw disengage) + the IIR cave (reg7 from cache)
 *   1 NOS Pulse  - the shipped unity pulse {0,0,1,1,0,0,0,0} (== picker NOS)
 *   2 NOS Mild   - leaky-hold r=0.70
 *   3 NOS Soft   - leaky-hold r=0.85
 *   4 ZOH        - uniform 7-phase hold (r=1)
 *   5 Deep Soft  - symmetric {0,.68,.28,.04,.04,.28,.68,0}
 *   6 HiBy Ref   - the stock V1.3 designed pulse (displaced by hunk 9)
 * Coefficient tables: gen_fir_personalities.py --c <name> (the design source;
 * response model validated to <=0.01 dB against both device-proven tables).
 *
 * Regs (datasheet v3.6): 32 = FIR RAM address ([7] coeff_stage, [6:0] addr),
 * 33..36 = the 32-bit Q31 coefficient LSB-first, 37 = [1] prog_we pulse /
 * [2] stage2_even / [0] prog_en.  The merge-cave hook intercepts ONLY reg 7
 * and reg 0xD - regs 32..37 pass raw.  The stage-2 image is the vendor's own
 * (all zero but idx 12/13 = 0x77CA8D00) and is uploaded unchanged with every
 * personality.  The FIR is PCM-only (DSD bypasses it) - same as shipped NOS.
 * Suspend/resume: reg 37 is RAM-volatile (probe step 7 never ran) - after a
 * resume the chip falls back to the built-in shape until the next re-pick;
 * the boot reapply covers cold boots. */
#define FIRCHARN 7
static const char16_t *const firchar_row_lbl[FIRCHARN] = {
    u"Filter Character: Standard", u"Filter Character: NOS Pulse",
    u"Filter Character: NOS Mild", u"Filter Character: NOS Soft",
    u"Filter Character: ZOH",      u"Filter Character: Deep Soft",
    u"Filter Character: HiBy Ref",
};

/* /data/.dpsmod/firchar: menu index 0..6, absent = 0 (Standard) */
static int firchar_state(void)
{
    int v = 0;
    FILE *f = fopen(MODDIR "/firchar", "r");
    if (f) { if (fscanf(f, "%d", &v) != 1) v = 0; fclose(f); if ((unsigned)v >= FIRCHARN) v = 0; }
    return v;
}

static void firchar_write(int v)
{
    FILE *f = fopen(MODDIR "/firchar", "w");
    if (f) { fprintf(f, "%d\n", v); fclose(f); }
}

/* ---------------- build 206: row 15 Scrobbler (scrobbler_spec.md §2) -------
 * Two-state cycle row, the reg-13 recipe: 0/1 state file
 * /data/.dpsmod/scrobble (absent = Off, the image default), applied live by
 * spawning S93 (idempotent, re-checks the state file) / killall. */
static const char16_t *const scrobble_lbl[2] = { u"Scrobbler: Off", u"Scrobbler: On" };

/* live, state-carrying titles for tr_wrap_lbl and the workers' updates */
static const char16_t *row_label(int row)
{
    switch (row) {
    case 9:  return iir_lbl[iir_state()];
    case 10: return dpll_row_lbl[dpll_cur()];
    case 11: return jit_lbl[flag_state(MOD13_JIT, 0)];
    case 12: return dith_lbl[flag_state(MOD13_DITH, 0)];
    case 13: return thd_lbl[flag_state(MOD13_THD, 0)];
    case 14: return firchar_row_lbl[firchar_state()];
    case 15: return scrobble_lbl[flag_state(MODDIR "/scrobble", 0)];
    default: return NULL;
    }
}

/* the rows 11..13 cycle worker: clone of iir_case_worker's shape (300 ms
 * debounce, state file, apply, title update via TR_GET_CHILD/orig_tv), but
 * the apply is one composed reg-13 byte through es9038_test (spec §2.4). */
static void reg13_case_worker(int which)     /* 0 = jit, 1 = dith, 2 = thd */
{
    static uint32_t last_t[3];
    uint32_t now = now_ms();
    if (now - last_t[which] < 300) return;
    last_t[which] = now;
    static const char *const path[3] = { MOD13_JIT, MOD13_DITH, MOD13_THD };
    static const int dflt[3] = { 0, 0, 0 };   /* 206r3: absent = Off for all three (stock 0xC0) */
    int v = flag_state(path[which], dflt[which]) ^ 1;
    /* VER 54 (the third review round, issue 5): apply the NEW pattern
     * FIRST (this row's new value composed with the other rows' saved
     * state), commit the state file only on success - a failed/NACKing
     * es9038_test write no longer leaves the row claiming a value the
     * chip never got (the previous value stays displayed and stays
     * saved). */
    int jit  = which == 0 ? v : flag_state(MOD13_JIT, 0);
    int dith = which == 1 ? v : flag_state(MOD13_DITH, 0);
    int thd  = which == 2 ? v : flag_state(MOD13_THD, 0);
    L("reg13: row %d -> %s (compose + es9038_test)", 11 + which, v ? "On" : "Off");
    if (reg13_apply_pattern((dith ? 0 : 0x80) | (thd ? 0 : 0x40) | (jit ? 0x20 : 0)) != 0) {
        L("reg13: the apply FAILED - the state file and the title keep the previous value");
        return;
    }
    FILE *f = fopen(path[which], "w");
    if (f) { fprintf(f, "%d\n", v); fclose(f); }
    int row = 11 + which;
    if (orig_tv && tr_row_vg[row]) {
        void *tv = ((tr_getchild_t)TR_GET_CHILD)(tr_row_vg[row], 0);
        if (tv) orig_tv(tv, 3, row_label(row), 1);
    }
#if !DPSMOD_FINAL
    L("reg13: readback window (expect data:0x%02x):",
      (flag_state(MOD13_DITH, 0) ? 0 : 0x80) | (flag_state(MOD13_THD, 0) ? 0 : 0x40) |
      (flag_state(MOD13_JIT, 1) ? 0x20 : 0));
    sh("echo 13 > " TESTNODE ";dmesg | tail -n 3 >> " MODDIR "/dpsmod.log");
    L("reg13: readback window end");
#endif
}

static void jit_case_worker(void)  { reg13_case_worker(0); }
static void dith_case_worker(void) { reg13_case_worker(1); }
static void thd_case_worker(void)  { reg13_case_worker(2); }

/* ---- adapter slot wrappers: poked into the identified play-settings adapter ---- */
static void *tr_poked_adapter;
static tr_vmethod_t tr_orig_cnt, tr_orig_lbl;

static int tr_wrap_cnt(void *self)
{
    int n = tr_orig_cnt(self, 0);
    if (self == tr_poked_adapter && n == 9) n = 16;   /* build 206: rows 0..15 (14 FIR char + 15 scrobbler) */
    return n;
}

static void *tr_wrap_lbl(void *self, int row)
{
    const char16_t *s = row_label(row);               /* settings v1: rows 9..13 ours */
    if (s) return (void *)(uintptr_t)s;
    return (void *)(uintptr_t)tr_orig_lbl(self, row);
}

/* ---------------- dps-l2-rea v12: the Digital Filter picker ----------------
 * (mechanism: report §18.)  The settings sub-lists reconfigure the EXISTING
 * listview in place: the "Up..." case 0x4a47a0 re-points the LV's data
 * source (+0x94) and selection (+0x9c) and the row-create loop re-runs;
 * the language screen 0x4a50e0 does the same and parks its own key tail
 * in the LV's +0x8c.  Our play-settings adapter object is the switchboard:
 * every row-create/refresh/mover reads +0x2c (label) and +0x30 (count)
 * live through its slots, so swapping those two slots on the SAME object
 * turns the screen into the 8-filter list; the +0x94 call re-runs the row
 * creation, and swapping back (with the +0x9c selection) restores the
 * settings list exactly the way "Up..." does.  ENTER applies through the
 * same path the boot reapply uses - data 33 (the saved filter index) plus
 * the Digital Filter mixer - and the close rebuild re-pulls every label
 * (row 9 = the IIR title via tr_wrap_lbl, row 1's value via the my_tv
 * hook, both reading live state). */
static int lv_passthru(void *lv, int event);   /* forward: reinstalled at close */
static int picker_tail(void *lv, int event);   /* forward: installed by open */

static const char *const filt8_name[8] = {
    "Fast Min-Phase", "Slow Min-Phase", "Fast Linear", "Slow Linear",
    "Apodizing", "Hybrid", "Brickwall", "NOS",
};
typedef int (*data_set_t)(int key, int val);
#define TR_DATA_SET 0x4209c0               /* lg_system_data_set */
#define TR_ROW_BOUND 0x4a6214              /* sltiu v0,s2,9 inside the row-create
                                             dispatcher (0x4a5c00): rows < 9 get
                                             the stock per-row WIDGET wiring;
                                             poked to a 0-bound while the picker
                                             lives so every row takes the plain
                                             viewgroup+title path (the one that
                                             builds the IIR row daily) */
#define TR_ROW_BOUND_9 0x2e420009           /* the stock instruction word */
#define TR_ROW_BOUND_0 0x2e420000           /* sltiu v0,s2,0 - never true */
#define TR_SET_CONTENT 0x457e80            /* lg_activity_set_content_view: the
                                             tail of stock's "Up..." case - THE
                                             screen-level repaint after an
                                             in-place LV reconfigure.  The
                                             instance comes from the app's own
                                             chain (see picker_show), never a
                                             build-time address. */

static int picker_active;

/* settings v1 §2.3: the v12 filter picker generalized into instances - the
 * filter list (opened from row 1) and the DPLL list (opened from row 10).
 * Everything else (adapter swap, row-bound 0 poke, cache clear, router wrap,
 * repaint, opening-release swallow, close/restore sequence) is instance-
 * agnostic and shared. */
typedef struct picker_inst {
    int n;                                    /* entry count */
    const char16_t *(*lbl)(int i);            /* entry label */
    int  (*cur)(void);                        /* initial highlight */
    void (*apply)(int i);                     /* apply entry i */
    int restore_row;                          /* settings row to re-select at close */
} picker_inst_t;
static const picker_inst_t *pk;               /* the open instance (NULL: settings) */
static int picker_restore_row;                /* close selection */

static uint32_t my_click_table[16];       /* the relocated case table (row_init
                                             pokes the row-1 dispatch to read it;
                                             entries are target - GP_APP) - defined
                                             here because the picker neutralizes it
                                             while the sub-list owns the screen */
static uint32_t my_click_saved[16];
static int picker_close_pending;          /* still neutralized after a close: the
                                             closing tap's parallel row-1 dispatch
                                             may be in flight; the passthru restores
                                             it on the next key */

static uint32_t picker_open_ms;         /* v12.3: when the picker opened - the
                                          opening tap's release arrives at the
                                          tail a tap-hold later and must not
                                          read as a pick */
static int picker_enter_swallowed;

static void picker_click_table_off(void)
{
    for (int i = 0; i < 16; i++) {
        my_click_saved[i] = my_click_table[i];
        my_click_table[i] = TR_EXIT_STUB - GP_APP;   /* the stock inert case (rows
                                                        2/4 use exactly this entry) */
    }
    L("v12.1: click table neutralized (every case -> the return-0 epilogue)");
}

static void picker_click_table_on(void)
{
    for (int i = 0; i < 16; i++) my_click_table[i] = my_click_saved[i];
    L("v12.1: click table restored");
}

static int picker_count(void *self, int arg)
{
    (void)self; (void)arg;
    return pk ? pk->n : 8;                    /* settings v1 §2.3: the open instance's count */
}

static void *picker_label(void *self, int row)
{
    (void)self;
    if (!pk || row < 0 || row >= pk->n) return (void *)(uintptr_t)u"?";
    return (void *)(uintptr_t)pk->lbl(row);
}

static void picker_adapter_swap(int on)
{
    if (!tr_poked_adapter) return;
    *(tr_vmethod_t *)((char *)tr_poked_adapter + 0x2c) =
        on ? (tr_vmethod_t)picker_label : (tr_vmethod_t)tr_wrap_lbl;
    *(tr_vmethod_t *)((char *)tr_poked_adapter + 0x30) =
        on ? (tr_vmethod_t)picker_count : (tr_vmethod_t)tr_wrap_cnt;
    L("v12: adapter slots -> %s", on ? "picker (sub-list)" : "settings (14 rows)");
}

/* v12.10: resolve the running activity instance the app's own way (the
 * accessor chain of lg_get_cur_activity_name), with validation. */
static void *picker_cur_activity(void)
{
    uint32_t b = *(uint32_t *)(uintptr_t)0x76a214;
    if (b < 0x71f810 || b > 0x797b70) return NULL;
    void *inst = *(void **)(uintptr_t)(b - 0x4d0);
    if (!inst) return NULL;
    uint32_t nm = *(uint32_t *)((char *)inst + 0x50);
    if (nm < 0x680000 || nm >= 0x6a0000) return NULL;
    return inst;
}

/* v12.4/v12.5/v12.6: the missing show call.  Stock's in-place list switch
 * ("Up...", 0x4a47a0) ends with lg_activity_set_content_view - the
 * screen-level repaint.  The function takes TWO args: (instance, content
 * view).  It clears the window's content container, re-adds the given
 * view, and re-adds the topbar (instance+0x34) - the full repaint.  Both
 * stock call sites render as one-arg in the decompiler (a dropped-a1
 * artifact, the same one that hid lg_create_object's name arg), so v12.4/
 * v12.5 called it with garbage in a1 and crashed inside add_view; the
 * instance chain and validation were correct all along.  Stock's tail
 * call passes instance->0x11c as the content view - the reconfigured
 * settings viewgroup - and so do we. */
static void picker_show(void)
{
    void *inst = picker_cur_activity();
    if (!inst) { L("v12.5: no current activity instance - repaint skipped"); return; }
    void *content = *(void **)((char *)inst + 0x11c);
    if (!content) { L("v12.6: instance %p has no content view - repaint skipped", inst); return; }
    L("v12.6: set_content_view(%p, content %p) - screen repaint", inst, content);
    ((int (*)(void *, void *))TR_SET_CONTENT)(inst, content);
}

/* v12.8: invalidate the LV's OWN row-view cache.  The refresh's cache
 * getter (FUN_0047c8c0) matches prep-list items by ROW INDEX and returns
 * the cached view whenever one exists - v12.7 proved the stock
 * lg_activity_prep_list_clear (reached via the global context) doesn't
 * touch this LV's lv+0x6c: the close's rebuild created rows 0..6, the
 * open's created none.  Zero each item's view field (the exact field the
 * getter tests: `*item != 0`) so every lookup misses and the rebuild
 * creates fresh rows through lv+0x98, which reads labels from the LIVE
 * adapter slots.  The orphaned old views stay attached until set_adapter
 * clears the rows container immediately after. */
static void picker_cache_clear(void *lv)
{
    char *prep = *(char **)((char *)lv + 0x6c);
    if (!prep) { L("v12.8: LV has no prep-list (nothing to clear)"); return; }
    tr_vmethod_t cnt = *(tr_vmethod_t *)(prep + 0x30);
    tr_vmethod_t get = *(tr_vmethod_t *)(prep + 0x2c);
    if (!cnt || !get) { L("v12.8: prep-list slots missing (cnt=%p get=%p)",
                          (void *)(uintptr_t)cnt, (void *)(uintptr_t)get); return; }
    int n = cnt(prep, 0);
    if (n < 0 || n > 64) n = 64;
    int cleared = 0;
    for (int i = 0; i < n; i++) {
        int *item = (int *)(void *)(intptr_t)get(prep, i);
        if (item && item[0]) { item[0] = 0; cleared++; }
    }
    L("v12.8: invalidated %d/%d cached row views on the LV prep-list %p",
      cleared, n, (void *)prep);
}

/* v12.10: the screen router.  The settings screen's outer viewgroup carries
 * its own key handler (outer+0x5c - the per-screen router that stock's
 * "Up..." case swaps when changing lists).  It fires the stock row
 * activations BY SELECTION: picker row 4's ENTER started the Equaliser
 * activity (v12.9's log: the pick never reached our tail), row 2's opened
 * the DSD-gain dialog (v12.8), and its RETURN exits the whole activity to
 * the launcher.  Wrap it while the picker lives: ENTER and RETURN belong
 * to the picker (our LV tail sees keys first - proven every round), and
 * everything else forwards to the stock router unchanged. */
static void *tr_outer_vg;
static tr_vmethod_t tr_saved_router;

static int picker_router_wrap(void *self, int event)
{
    int code  = event ? *(int *)(void *)((char *)event + 8) : -1;
    int phase = event ? *(int *)(void *)((char *)event + 4) : -1;
    if (code == 16 || code == 32) {
        /* v12.11: the router (0x4a6d20) is a RELEASE-phase dispatch over
         * the settings screen's own case table (0x695294, gp-relative
         * entries) plus the activity back - it does NOT forward keys;
         * its RETURN VALUE gates the framework's view-tree delivery.
         * v12.10's return-1 starved our tail (the picker opened and
         * navigated, then stuck: no pick, no cancel).  Skip the stock
         * router for ENTER/RETURN but return NOT-HANDLED: the framework
         * continues into the view tree, our LV tail gets the key, and
         * the stock row activations / the launcher-back never run. */
        if (phase == 2)
            L("v12.11: router skip code=%d (dispatch suppressed, delivery continues)", code);
        return 0;
    }
    return tr_saved_router ? tr_saved_router(self, event) : 0;
}

static void picker_close(void *lv)
{
    picker_adapter_swap(0);
    tr_vmethod_t m94 = *(tr_vmethod_t *)((char *)lv + 0x94);
    tr_vmethod_t m9c = *(tr_vmethod_t *)((char *)lv + 0x9c);
    /* v12.9: restore the stock row wiring (the bound back to 9) BEFORE the
     * settings rebuild - the settings rows need their per-row widgets. */
    if (poke(TR_ROW_BOUND, TR_ROW_BOUND_9))
        L("v12.9: row-bound RESTORE failed - settings rows will be plain!");
    else
        L("v12.9: row bound restored -> 9");
    /* v12.8: same on the way back - the cache now holds the PICKER's rows. */
    picker_cache_clear(lv);
    L("v12.5: close - set_adapter back to the settings list");
    if (m94) m94(lv, (int)(intptr_t)tr_poked_adapter);   /* re-run the row create with 10 rows */
    /* v12.12: stock's "Up..." case sets the SCROLL before the selection
     * (case 0x4a47a0: `*(lv+0xcc) = scroll` precedes the +0x9c call); the
     * reversed order let the selection-mover clamp against the picker's
     * stale viewport after scrolled sessions - the focus sometimes landed
     * one row off (DSD Gain instead of Digital Filter).  Scroll first,
     * then select - stock's order. */
    *(int *)((char *)lv + 0xcc) = 0;
    L("v12.5: close - scroll home, then the selection to the opener row (%d)", picker_restore_row);
    if (m9c) m9c(lv, picker_restore_row);   /* settings v1 §2.3: row 1 (filter) or 10 (DPLL) */
    *(tr_vmethod_t *)((char *)lv + 0x8c) = (tr_vmethod_t)lv_passthru;
    picker_active = 0;
    if (tr_outer_vg && tr_saved_router) {
        *(tr_vmethod_t *)((char *)tr_outer_vg + 0x5c) = tr_saved_router;
        L("v12.10: screen router restored (%p)", (void *)(uintptr_t)tr_saved_router);
    }
    tr_outer_vg = NULL;
    tr_saved_router = NULL;
    picker_show();                              /* repaint the settings list */
    /* the click table stays neutralized: the closing tap's parallel row-1
     * dispatch may still be in flight, and restoring here could re-open
     * the picker mid-drain.  The passthru restores it on the next key. */
    picker_close_pending = 1;
    L("v12.1: picker closed - settings list restored (m94=%p m9c=%p, table restore pending)",
      (void *)(uintptr_t)m94, (void *)(uintptr_t)m9c);
}

/* settings v1 §2.3: the FILTER instance's apply (was picker_apply) */
static void filt_apply(int i)
{
    /* VER 52 (the pre-flash review): the bounds guard - mixer_of/filt8_name
     * are NFILT-sized and were indexed unguarded (the harness itself called
     * this with 8 = a real OOB read). */
    if (i < 0 || i >= NFILT) return;
    uint32_t t0 = now_ms();
    char cmd[128];
    snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER " %d", mixer_of[i]);
    pthread_mutex_lock(&fir_mx);
    /* VER 53 (the second review round): the cset runs FIRST and the state
     * (data33 + the firchar reset) commits only on success - VER 52 wrote
     * both before/around the cset, so a failed cset left the UI claiming
     * the new filter + Standard while the old filter/FIR still played.
     * Value 7 (NOS) fires the kernel cave: while the kernel table is
     * gated (fir_kmem_dead) it must not - the raw script engages NOS
     * instead (the cave would upload a corrupt/personality table). */
    int st;
    if (i == 7 && fir_kmem_dead) {
        st = nos_engage_script();
        if (st == 0) L("v12: saved NOS engaged via the raw script (the kernel table is gated)");
        else {
            /* VER 54 (the third review round, issue 5): the raw script
             * mutes ALL EIGHT volume regs before it can die under set -e
             * - restore them through the IIRAPPLY cave before returning
             * (it restores the volumes + the iir bits and never touches
             * reg 37 or the shape bits, so a still-engaged character
             * survives it).  The state stays unchanged either way: the
             * commit below is success-gated. */
            char rc_cmd[128];
            snprintf(rc_cmd, sizeof rc_cmd, "amixer -q cset " MIXER " %d", 9 + iir_state());
            int rs = sh(rc_cmd);
            L("v12: the gated raw NOS engage FAILED (script status %d) - the volume/iir restore cset ran (status %d); the state is unchanged",
              st, rs);
        }
    } else {
        st = sh(cmd);
    }
    if (st != 0) {
        pthread_mutex_unlock(&fir_mx);
        L("v12: filter %d ('%s') apply FAILED (status %d) - the state is unchanged, the row still claims the previous filter",
          i, filt8_name[i], st);
        return;
    }
    ((data_set_t)TR_DATA_SET)(33, i);       /* the cycler's saved-index data id */
    /* build 206: cross-row coherence (fir_personality_spec §5) - every
     * Digital Filter pick re-routes oversampling through the kernel's own
     * path (shapes 0-7 disengage any custom FIR via the stock restore
     * branch; the NOS entry engages the kernel's own FIR), so the custom
     * personality is no longer what's playing: the firchar row goes back
     * to Standard (the picker close rebuild re-pulls its title).  No chip
     * writes here - the kernel did the work. */
    if (firchar_state() != 0) {
        firchar_write(0);
        L("206: firchar -> Standard (Digital Filter pick re-routed oversampling)");
    }
    pthread_mutex_unlock(&fir_mx);
    L("v12: applied filter %d ('%s'): data33 + mixer %d (status %d, %u ms)",
      i, filt8_name[i], mixer_of[i], st, now_ms() - t0);
    /* 206r3 (§29.12): re-assert the saved IIR after every Digital Filter
     * pick.  The kernel's NOS-exit / FIR-disable path writes reg 7 with
     * the patch-0 ori 0x40 (iir bits = 47.44) regardless of the row
     * state, so leaving kernel-NOS silently moved the IIR to 47.44
     * while the row kept showing the user's value - until the next IIR
     * interaction.  The es9038_test reg-7 merge (kernel patch 0b) puts
     * the row's value back into both the driver cache and the live chip. */
    iir_apply(iir_state());
    /* v12.12: silicon proof, the IIR row's instrument: the driver's
     * es9038_test single-arg read printks the live reg 7 (§16.6) - the
     * filter_shape bits [7:5] should now read the mixer value (NOS rides
     * the programmable-FIR path, reg 37, instead).  The kernel tail lands
     * between the markers (dlog is O_APPEND). */
#if !DPSMOD_FINAL
    L("v12.12: filter reg-7 readback window (expect shape [7:5] = %d):", mixer_of[i]);
    sh("echo 7 > " TESTNODE ";"
       "dmesg | tail -n 4 >> " MODDIR "/dpsmod.log");
    L("v12.12: filter readback window end");
#endif
}

/* ---------------- settings v1 §2.3: the DPLL instance ---------------- */
static const char16_t *filt_entry_lbl(int i)
{
    if (i < 0 || i >= NFILT) return u"?";
    return label_of[i];
}

static int filt_cur(void)
{
    int v = orig_get ? orig_get(33) : 0;
    if (v < 0 || v >= NFILT) v = 0;
    return v;
}

static const char16_t *dpll_entry_label(int i)
{
    if (i < 0 || i >= 5) return u"?";
    return dpll_entry_lbl[i];
}

static int dpll_cur(void)
{
    int v = dpll_state();
    for (int i = 0; i < 5; i++)
        if (dpll_val[i] == v) return i;
    return 3;                                /* state 1 = the absent-file default */
}

static void dpll_apply(int i)
{
    if (i < 0 || i >= 5) return;
    /* VER 54 (the third review round, issue 5): apply FIRST, commit the
     * state file only on success - a failed/NACKing cset no longer leaves
     * the row claiming a bandwidth the chip never got. */
    char cmd[128];
    snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER_DPLL " %d", dpll_val[i]);
    uint32_t t0 = now_ms();
    int st = sh(cmd);
    if (st != 0) {
        L("v13: DPLL %d apply FAILED (status %d) - the state file keeps the previous value", dpll_val[i], st);
        return;
    }
    FILE *f = fopen(MODDIR "/dpll", "w");  /* written only when the user picks */
    if (f) { fprintf(f, "%d\n", dpll_val[i]); fclose(f); }
    L("v13: applied DPLL %d (status %d, %u ms)", dpll_val[i], st, now_ms() - t0);
#if !DPSMOD_FINAL
    L("v13: reg12 readback window (expect dpll nibble %X):", dpll_val[i]);
    sh("echo 12 > " TESTNODE ";dmesg | tail -n 3 >> " MODDIR "/dpsmod.log");
    L("v13: reg12 readback window end");
#endif
}

static const picker_inst_t filt_inst = { NFILT, filt_entry_lbl, filt_cur, filt_apply, 1 };
static const picker_inst_t dpll_inst = { 5,     dpll_entry_label, dpll_cur, dpll_apply, 10 };

/* ---------------- build 206: the FIR personality picker instance -----------
 * Tables emitted by gen_fir_personalities.py --c <name> (the design source);
 * stage-1 RAM image = 128 Q31 words, stage-2 = the vendor's 16-word image,
 * uploaded unchanged with every personality (report §26.3). */
static void picker_open(const picker_inst_t *inst);   /* defined below (the v12 machinery) */
/* stage-1 RAM image: nos_pulse (gen_fir_personalities.py) */
static const unsigned int fir_nos_pulse[128] = {
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x7FFFFFFF, 0x7FFFFFFF, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
};
/* stage-1 RAM image: nos_mild (gen_fir_personalities.py) */
static const unsigned int fir_nos_mild[128] = {
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x53B14334, 0x3A95AF0A, 0x290260ED, 0x1CB4DD73, 0x1418349D, 0x0E10F1A1, 0x09D8A924,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
};
/* stage-1 RAM image: nos_soft (gen_fir_personalities.py) */
static const unsigned int fir_nos_soft[128] = {
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x3884BFE8, 0x300A6FEB, 0x28D5ABEE, 0x22B59EF1, 0x1D80C71A, 0x1913DC6F, 0x1550E1C5,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
};
/* stage-1 RAM image: zoh (gen_fir_personalities.py) */
static const unsigned int fir_zoh[128] = {
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x24924922, 0x24924925, 0x24924925, 0x24924925, 0x24924925, 0x24924925, 0x24924925,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
};
/* stage-1 RAM image: deep_soft (gen_fir_personalities.py) */
static const unsigned int fir_deep_soft[128] = {
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x570A3D71, 0x23D70A3D, 0x051EB852, 0x051EB852, 0x23D70A3D, 0x570A3D71, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
};
/* stage-1 RAM image: hiby_ref (gen_fir_personalities.py) */
static const unsigned int fir_hiby_ref[128] = {
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x1B1C4DA5, 0x5378435D, 0x5B174C51, 0x2AF75D0C, 0x0A646235, 0x01905F97, 0xFF6803D5,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
};

/* the vendor's stage-2 image (all zero but idx 12/13 = 0x77CA8D00 x0.9359):
 * uploaded unchanged with EVERY personality - we follow the loader, not the
 * datasheet (report §26.3). */
static const unsigned int fir_stage2[16] = {
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x77CA8D00, 0x77CA8D00, 0x00000000, 0x00000000,
};

static const char *const firchar_name[FIRCHARN] = {
    "Standard", "NOS Pulse", "NOS Mild", "NOS Soft", "ZOH", "Deep Soft", "HiBy Ref",
};

/* the helper script, regenerated per pick: the vendor loader sequence with
 * the kernel cave's mute discipline.  Volume restore = the device-proven IIR
 * apply cave (amixer cset Digital Filter 9+iir): the cave's save reads the
 * DRIVER CACHE (raw writes never touched it), so its restore rewrites the
 * true channel volumes to the chip - deterministic without the (unprobed)
 * dmesg reg-16/17 readback path.  The cave also re-asserts reg 7's iir bits;
 * shape is irrelevant while the custom FIR is engaged. */
static void fir_emit_word(FILE *f, int idx, uint32_t w)
{
    /* 206r3 (report §29.10): the data bytes go to regs 33-36 LSB-first -
     * exactly the kernel's own Audio_Filter_stage1/2 sequence (0x8034c00c:
     * reg32<-idx, then i2c_write(33, w), (34, w>>8), (35, w>>16),
     * (36, w>>24), then (37, prog_we)) and the datasheet's Register
     * 33-36: Programmable FIR RAM Data.  The 206/206r2 emit used
     * "3%d" with j+1 - regs 31-34 - so byte0 spammed reg 31 (THD
     * Compensation C3's high byte) and byte1 OVERWROTE the RAM address
     * before the pulse: the coefficients landed at address = byte1 with
     * data = {byte2, byte3, stale, stale} - a scrambled filter on every
     * personality (the fake-chip harness caught it, report §29.10). */
    fprintf(f, "echo \"32 0x%02X\" > $T\n", idx);
    for (int j = 0; j < 4; j++)
        fprintf(f, "echo \"%d 0x%02X\" > $T\n", 33 + j, (unsigned)((w >> (8 * j)) & 0xFF));
    fprintf(f, "echo \"37 0x02\" > $T\n");
}

/* the per-pick stage-1 RAM image (index = the menu row); also the source
 * for the 206r4 kernel-table route (fir_apply_only) */
static const unsigned int *const fir_tab[FIRCHARN] = {
    NULL, fir_nos_pulse, fir_nos_mild, fir_nos_soft, fir_zoh, fir_deep_soft, fir_hiby_ref,
};

static int fir_write_script(int which)
{
    FILE *f = fopen(MODDIR "/fir.sh", "w");
    if (!f) { L("firchar: cannot write " MODDIR "/fir.sh - apply aborted"); return -1; }
    fprintf(f, "#!/bin/sh\n# libdpsmod build 206r4: FIR personality apply (the /dev/mem fallback route)\n");
    /* VER 53 (the second review round): fail-fast.  The old script's exit
     * status was the LAST command's - a failed raw write (disengage or an
     * upload word) was masked by the successful closing amixer cset, so
     * fir_apply_only() returned 0 for a half-applied filter.  set -e
     * aborts at the FIRST failed write or cset (a failed redirect makes
     * the whole line fail), the engage never runs after a partial
     * upload, and the caller's status check finally means something.
     * (dash-portable: no ERR trap - the exit status is the failing
     * command's own, which the mod logs.) */
    fprintf(f, "set -e\n");
    fprintf(f, "T=%s\n", TESTNODE);
    /* v51 (report §29.13): mute ALL EIGHT volume regs (16-23 <- 0xFF).
     * The round-7 device probe (reg-20 readback 0xFF while playback
     * continued at normal level) plus the COMPLETE setter re-disassembly
     * settled the round-5 decode's truncation: es9038pro_set_lrch_volume
     * 0x8034b96c (ch1) chip-writes regs 0x14/0x16/0x10/0x12 = 20/22/16/18
     * (the round-5 read stopped after the first two calls and missed the
     * post-epilogue pair), 0x8034b8d8 mirrors ch2 with 21/23/17/19 - the
     * setters touch every volume reg, and the closing cset's cave mutes
     * and restores all eight from the driver cache (device-probed:
     * reg 16 read 0x16 -> 0xFF -> 0x16 across the cset window).  So the
     * full raw mute is exactly invertible by the same cset, and the
     * previous 20-23-only mute was inaudible (half the converter set).
     * The round-5 "stuck mute" is corrected in place: the flashed 206
     * carried the §29.10 scrambled emit - the garbage filter was the
     * silence, and the stream-start filter re-assert (stub 3, reg37<-0)
     * is what cleared it at the track change, not the volume registers. */
    fprintf(f, "echo \"16 0xFF\" > $T\necho \"17 0xFF\" > $T\n"
               "echo \"18 0xFF\" > $T\necho \"19 0xFF\" > $T\n"
               "echo \"20 0xFF\" > $T\necho \"21 0xFF\" > $T\n"
               "echo \"22 0xFF\" > $T\necho \"23 0xFF\" > $T\n");
    fprintf(f, "usleep 200000 2>/dev/null || sleep 1\n");
    if (which == 0) {
        int saved = orig_get ? orig_get(33) : -1;
        if (saved == 7 && fir_kmem_dead) {
            /* VER 53 (the second review round): the saved filter is NOS but
             * the kernel table is in an unknown state - NEVER fire the cave
             * (it would upload the corrupt/personality table as "NOS").
             * Engage NOS through the raw upload instead: the unity pulse
             * IS the NOS kernel (the personality-1 twin), the closing IIR
             * cave restores all eight volumes. */
            for (int i = 0; i < 128; i++) fir_emit_word(f, i, fir_tab[1][i]);
            fprintf(f, "echo \"37 0x04\" > $T\n");          /* stage-1 loop end (drop prog_we) */
            for (int i = 0; i < 16; i++) fir_emit_word(f, 0x80 | i, fir_stage2[i]);
            fprintf(f, "echo \"37 0x04\" > $T\n");          /* stage-2 loop end (same ending) */
            fprintf(f, "echo \"37 0x05\" > $T\n");          /* engage: prog_en | stage2_even */
        } else {
            /* Standard: disengage while muted (the stock shape path raw-writes
             * reg 37 = 0 too, but before its own mute; muted-first is strictly
             * safer for a live chip-mode switch). */
            fprintf(f, "echo \"37 0x00\" > $T\n");
            if (saved == 7) {
                /* saved NOS, kernel table healthy: re-engage the kernel's
                 * own NOS via the cave right after the disengage.  VER 53:
                 * the || fallback restores all eight volumes if the cave
                 * cset fails (the old early return left them raw-muted
                 * with no recovery); set -e keeps the failure visible to
                 * the caller when BOTH csets fail, and fir_apply's
                 * reg37==5 verify catches a silent non-engage. */
                fprintf(f, "usleep 200000 2>/dev/null || sleep 1\n");
                fprintf(f, "amixer -q cset " MIXER " 8 || amixer -q cset " MIXER " %d\n", 9 + iir_state());
                fclose(f);
                return 0;
            }
        }
    } else {
        for (int i = 0; i < 128; i++) fir_emit_word(f, i, fir_tab[which][i]);
        fprintf(f, "echo \"37 0x04\" > $T\n");              /* stage-1 loop end (drop prog_we) */
        for (int i = 0; i < 16; i++) fir_emit_word(f, 0x80 | i, fir_stage2[i]);
        fprintf(f, "echo \"37 0x04\" > $T\n");              /* stage-2 loop end (same ending) */
        fprintf(f, "echo \"37 0x05\" > $T\n");              /* engage: prog_en | stage2_even */
    }
    fprintf(f, "usleep 200000 2>/dev/null || sleep 1\n");
    /* v52 (the pre-flash review's issue 5): the closing cset.  For a
     * PERSONALITY apply this is purely the volume restore (the IIR cave,
     * all eight regs from the driver cache) - the raw route never cleared
     * the cache's shape bits, so the cave re-asserts the user's own shape
     * + iir, exactly as before.  For STANDARD it is now ALSO the shape
     * reconciliation: a kernel-table-route character apply cleared the
     * cache's reg-7 shape bits to 000 (FIR_EN(1) does that even on a
     * NACKed engage), and the old unconditional 9+iir close preserved
     * them - leaving the chip on Fast Linear while the DF row still
     * claimed the saved shape.  Standard now closes with the SAVED
     * shape's own cset first (0..6 = the stock shape path restores the
     * shape bits; 7 = NOS: re-engage the kernel's own cave with the
     * restored unity table - the row says NOS, the chip plays NOS;
     * unknown = keep the old fallback), then the IIR cave for the volume
     * restore + the iir re-assert (it preserves the just-restored shape
     * bits).  df_shape_reconcile() is the same recipe for the failed-pick
     * path. */
    if (which == 0) {
        int saved = orig_get ? orig_get(33) : -1;
        if (saved >= 0 && saved < NFILT && saved != 7)
            fprintf(f, "amixer -q cset " MIXER " %d\n", mixer_of[saved]);
        /* saved == 7 (NOS) closed inside the which==0 block above; an
         * unknown saved index keeps the old IIR-cave fallback */
    }
    fprintf(f, "amixer -q cset " MIXER " %d\n", 9 + iir_state());   /* volume restore via the IIR cave */
    fclose(f);
    return 0;
}

/* ---------------- build 206r4: the kernel-table route (§29.13) --------------
 * The round-7 device session: the test-node echo route costs ~7-10 ms per
 * write (~870 writes = the 6.5-9 s apply), and its 20-23 raw mute is
 * inaudible.  The kernel's own NOS cave does the whole job at kernel speed
 * with the FULL setter mute - so we let it: write our 128-word stage-1
 * table into the kernel's rodata table (never-wired rodata, read only
 * inside Audio_FIR_Init), fire `amixer cset "..." 8` (the cave: all-eight
 * setter mute, 200 ms, Audio_FIR_Init = OUR stage-1 + the vendor stage-2,
 * FIR_EN(1) = reg37<-5 + the cache's reg-7 shape bits cleared to 000, 200 ms,
 * restore), then write the unity pulse back so the stock DF->NOS entry stays
 * honest.  Plain lseek+write on /dev/mem - deliberately NOT mmap: the
 * kernel's copy_from_user lands through its own cached direct-map alias,
 * the SAME alias Audio_FIR_Init later reads through, so there is no second
 * cache alias to manage (an mmap route - cached or O_SYNC - would create a
 * user alias and either a coherence or a stale-kernel-line hazard; the
 * X1000's aliasing VIPT caches make that a real trap).  Verified on the
 * device: the table reads back with the hunk-9 unity pulse at taps 26/27
 * and a same-bytes /dev/mem round-tr write succeeds (no STRICT_DEVMEM);
 * the player runs as root.  The harness overrides FIR_KMEM_PATH with a
 * scratch file - lseek+write behave identically on regular files. */
#ifndef FIR_KMEM_PATH
#define FIR_KMEM_PATH "/dev/mem"
#endif
#define FIR_TBL1_PHYS 0x41d5a4u   /* the kernel stage-1 table's physical addr (kseg0 0x8041d5a4) */

/* VER 52 (the pre-flash review): the table-swap route is now a checked
 * TRANSACTION (fir_kmem_dead is defined with fir_mx above - VER 53 made
 * it a self-healing state; see there). */

#ifdef KM_TEST
/* the harness' failure-injection seam (the KM_TEST precedent: production
 * never defines it, so the shipped .so is unchanged) - wraps the raw
 * write so a partial write can be staged deterministically. */
extern ssize_t km_test_kmem_write(int fd, const void *buf, size_t n);
#endif

/* one 512-byte transfer at the table offset: tbl_out != NULL = write it
 * into the kernel table, tbl_in != NULL = read the kernel table into it.
 * *moved reports how many bytes took (the partial-write repair log).
 * NOT close(fd) anywhere in here: zig cc's mipsel codegen calls libc's
 * cpic cancellation-point wrappers with a plain jal, which never sets
 * t9 - the wrapper's GOT setup then jumps through garbage (the harness
 * caught close() under qemu; keymap.inc's interposer has the same
 * syscall fallback).  open/lseek/write are not cancellable and take the
 * plain-syscall path; read IS cancellable, so it goes via syscall too. */
static int fir_kmem_xfer(const unsigned int *tbl_out, unsigned int *tbl_in, size_t *moved)
{
    if (!tbl_out && !tbl_in) return -1;
    int fd = open(FIR_KMEM_PATH, (tbl_out ? O_RDWR : O_RDONLY) | O_CLOEXEC);
    if (fd < 0) return -1;
    int ok = -1;
    size_t done = 0;
    if (lseek(fd, (off_t)FIR_TBL1_PHYS, SEEK_SET) == (off_t)FIR_TBL1_PHYS) {
        ok = 0;
        while (done < 128u * 4u) {
            ssize_t n;
            if (tbl_out) {
#ifdef KM_TEST
                n = km_test_kmem_write(fd, (const unsigned char *)tbl_out + done, 128u * 4u - done);
#else
                n = write(fd, (const unsigned char *)tbl_out + done, 128u * 4u - done);
#endif
            } else {
                n = syscall(SYS_read, fd, (unsigned char *)tbl_in + done, 128u * 4u - done);
            }
            if (n <= 0) { ok = -1; break; }
            done += (size_t)n;
        }
    }
    if (moved) *moved = done;
    syscall(SYS_close, fd);
    return ok;
}

/* the identity allow-list: the hunk-9 unity pulse (the table's state
 * between applies) or one of our own personalities (a previous process
 * that died mid-swap - the swap below still restores unity after its
 * cset, so proceeding is the repair).  Anything else = the address is
 * wrong or a foreign kernel lives here: REFUSE, never blind-write 512
 * bytes of arbitrary physical memory.
 * VER 53 (the second review round): fir_hiby_ref is EXCLUDED - it is the
 * stock V1.3 stage-1 table VERBATIM (audit section F asserts it: the
 * "HiBy Ref" personality reproduces HiBy's own designed pulse, BY
 * DESIGN), so a content check that admits it also admits an UNPATCHED
 * stock kernel, whose rodata we would then corrupt (write a personality,
 * fire a cset the stock kernel ignores, overwrite the stock table with
 * the unity pulse).  The cost of excluding it: a crashed mid-swap
 * HiBy-Ref apply is no longer self-healing through the fast route - it
 * lands on the script route, which is exactly the designed fallback. */
static int fir_table_known(const unsigned int *t)
{
    if (!memcmp(t, fir_nos_pulse, 128u * 4u)) return 1;
    for (int i = 1; i < FIRCHARN; i++) {
        if (i == 6) continue;               /* fir_hiby_ref == the stock table: never allow-listed */
        if (!memcmp(t, fir_tab[i], 128u * 4u)) return 1;
    }
    return 0;
}

/* VER 53 (the second review round): the verified unity repair - write the
 * pulse, read it back, memcmp.  Used both to heal a latched-dead route
 * (each refusal re-attempts one repair: /dev/mem half-broken at the
 * failed swap may be whole again later in the session) and to retry the
 * post-cset restore, so "dirty table" is a persistent, self-healing
 * state rather than a silent one-way latch. */
static int fir_kmem_repair(void)
{
    unsigned int chk[128];
    if (fir_kmem_xfer(fir_nos_pulse, NULL, NULL) != 0) return -1;
    if (fir_kmem_xfer(NULL, chk, NULL) != 0) return -1;
    if (memcmp(chk, fir_nos_pulse, 128u * 4u) != 0) return -1;
    return 0;
}

/* VER 54 (the third review round, issue 4): the gate is a PERSISTENT,
 * two-cause state.  fir_kmem_dead gates every `cset 8` path for the
 * session; fir_kmem_repairable records WHY (see its comment at the
 * declaration), and the kmemgate state file carries the latch across
 * player crashes/restarts - a process that died mid-swap left the kernel
 * table holding a personality/mixed table, and the restarted process must
 * not fire the cave at it before its first identity read.  Cleared ONLY
 * by a read-verified pass (a verified unity repair, or - for the
 * untrusted arm - a read-only identity pass: a reboot/reflash resets the
 * kernel table from the image). */
static void fir_kmem_latch(int repairable)
{
    if (fir_kmem_dead && fir_kmem_repairable == repairable) return;   /* already latched this way */
    fir_kmem_dead = 1;
    fir_kmem_repairable = repairable;
    FILE *f = fopen(MODDIR "/kmemgate", "w");
    if (f) { fprintf(f, "%s\n", repairable ? "dirty" : "untrusted"); fclose(f); }
    L("firchar: the kernel-table gate LATCHED (%s) and persisted to " MODDIR "/kmemgate - it survives player restarts",
      repairable ? "dirty: our own swap broke the table - a verified unity repair is allowed"
                 : "untrusted: the table is not ours - it is NEVER written, the script route only");
}

static void fir_kmem_gate_clear(void)
{
    fir_kmem_dead = 0;
    fir_kmem_repairable = 0;
    unlink(MODDIR "/kmemgate");
}

/* the persistent gate's boot read: a previous process may have latched
 * the gate and died; the file is the only state that survives the
 * restart.  Called from dpsmod_init (mode bit 1 only - the FIR routes
 * exist only with the code patches). */
static void fir_kmem_gate_load(void)
{
    FILE *f = fopen(MODDIR "/kmemgate", "r");
    if (!f) return;
    char why[32] = {0};
    int got = fscanf(f, "%31s", why);
    fclose(f);
    if (got != 1) return;
    if (!strcmp(why, "untrusted")) {
        fir_kmem_dead = 1;
        fir_kmem_repairable = 0;
        L("firchar: the persisted kernel-table gate (UNTRUSTED) re-armed from " MODDIR "/kmemgate - the cave paths stay away from the table until a read-only re-check passes");
    } else if (!strcmp(why, "dirty")) {
        fir_kmem_dead = 1;
        fir_kmem_repairable = 1;
        L("firchar: the persisted kernel-table gate (DIRTY) re-armed from " MODDIR "/kmemgate - the first apply re-attempts the verified unity repair");
    }
}

/* engage NOS without the kernel table: the raw script route uploads the
 * unity pulse (which IS the NOS kernel) straight to the chip, closing
 * with the IIR cave's all-eight-reg volume restore.  VER 53: every path
 * that would fire `cset 8` while the kernel table is in an unknown state
 * (fir_kmem_dead - a swap whose unity restore could not be repaired)
 * redirects here, so the kernel cave can never upload a corrupt or
 * personality table as "NOS".  Callers hold fir_mx. */
static int nos_engage_script(void)
{
    if (fir_write_script(1) != 0) return -1;
    int st = sh("sh " MODDIR "/fir.sh");
    if (st != 0) L("firchar: the raw NOS engage FAILED (script status %d)", st);
    return st;
}

/* the kernel-table route as one transaction: identity preflight ->
 * personality write -> cave cset -> unity restore (retried, verified).
 * Callers hold fir_mx.  Returns 0 = applied, -1 = the caller falls to
 * the script route, -2 = a cset RAN and failed (reconcile needed). */
static int fir_kmem_route(int i)
{
    if (fir_kmem_dead) {
        if (fir_kmem_repairable) {
            /* VER 53: the dirty latch is a persistent state, not a life
             * sentence - re-attempt one VERIFIED repair before refusing
             * (self-heal inside the session).  VER 54: only the DIRTY arm
             * repairs - our own swap broke the table, so the kernel is
             * known-patched and the unity write is legitimate. */
            if (fir_kmem_repair() == 0) {
                fir_kmem_gate_clear();
                L("firchar: the kernel-table route REPAIRED (the unity pulse read back verified) - back in service");
            } else {
                return -1;
            }
        } else {
            /* VER 54 (the third review round, issue 4): the UNTRUSTED arm
             * - an identity refusal or a read failure latched the gate.
             * NEVER write (the table may be a stock kernel's rodata - the
             * VER 53 catastrophe); re-evaluate READ-ONLY on every apply:
             * a reboot/reflash resets the kernel table from the flashed
             * image, and the persisted gate must clear when the table
             * reads as ours again (the unity pulse or one of our
             * personalities). */
            unsigned int chk[128];
            if (fir_kmem_xfer(NULL, chk, NULL) == 0 && fir_table_known(chk)) {
                fir_kmem_gate_clear();
                L("firchar: the kernel table reads as ours again - the untrusted gate cleared (a reboot/reflash resets the table)");
            } else {
                return -1;
            }
        }
    }
    unsigned int ktbl[128];
    if (fir_kmem_xfer(NULL, ktbl, NULL) != 0) {
        /* VER 54 (issue 4): a READ failure arms the untrusted gate too -
         * /dev/mem unreadable means the table state is unknown, and every
         * later `cset 8` path must stay away from the cave. */
        fir_kmem_latch(0);
        L("firchar: the kernel table cannot be read - the gate armed (untrusted, persisted), the script route");
        return -1;
    }
    if (!fir_table_known(ktbl)) {
        /* VER 54 (issue 4): the identity refusal arms the untrusted gate -
         * a stock/junk/crashed-mixed table must never be uploaded as
         * "NOS" by a later Digital-Filter NOS pick, Standard-with-saved-
         * NOS, the give-up reconcile, or the boot saved-7 cset.  Nothing
         * is written here (the VER 52/53 refusal semantics). */
        fir_kmem_latch(0);
        L("firchar: the kernel table is not the expected image - the gate armed (untrusted, persisted), the script route, nothing written");
        return -1;
    }
    uint32_t t0 = now_ms();
    size_t moved = 0;
    if (fir_kmem_xfer(fir_tab[i], NULL, &moved) == 0) {
        int st = sh("amixer -q cset " MIXER " 8");
        int rr = -1;
        /* VER 54 (the third review round): the post-cset restore is
         * READ-VERIFIED now (write + read + memcmp via fir_kmem_repair).
         * VER 53's plain xfer loop checked only the write() return, so a
         * write that reported success but left stale bytes latched
         * nothing - a personality table stayed in kernel memory for a
         * later `cset 8` to upload as "NOS". */
        for (int k = 0; k < 3 && rr != 0; k++)              /* retry the post-cset restore */
            rr = fir_kmem_repair();
        if (rr != 0) fir_kmem_latch(1);   /* unknown kernel-table state: gate the cave + re-repair per apply */
        if (st != 0) {
            L("firchar: the cave cset FAILED (status %d) - %s not engaged", st, firchar_name[i]);
            return -2;     /* the cset RAN: the cache shape bits are cleared - the caller must reconcile (a -1 would mean nothing ran) */
        }
        if (rr != 0) L("firchar: WARNING - the verified unity restore failed after 3 tries; the kernel-table route is gated (persisted; NOS rides the script) until a repair verifies");
        L("firchar: -> %s (kernel-table route, %u ms)", firchar_name[i], now_ms() - t0);
        /* VER 53 note: the return stays 0 when only the RESTORE failed -
         * the chip IS engaged with the right personality (the cset
         * uploaded the table we just wrote), so a "failed" return here
         * would trigger a shape reconcile that DISengages a correctly
         * engaged character.  The dirty table itself is carried by
         * fir_kmem_dead, which now gates every cset-8 path and
         * re-attempts the repair - the second review's "do not report
         * success when the restore failed" is answered by making the
         * dirty state persistent, visible, and self-healing instead. */
        return 0;
    }
    /* a partial or failed write: ALWAYS attempt the unity repair before
     * falling back - the next stock DF->NOS must never upload a mixed
     * table.  VER 54: the repair is READ-VERIFIED (fir_kmem_repair), and
     * a failed repair latches the DIRTY gate (which persists across
     * restarts, gates every cset-8 path, and re-attempts the repair at
     * the next apply). */
    int rr = -1;
    for (int k = 0; k < 3 && rr != 0; k++)
        rr = fir_kmem_repair();
    if (rr != 0) {
        fir_kmem_latch(1);
        L("firchar: partial table write (%zu B) AND the verified unity repair failed after 3 tries - the route is gated (persisted), the script route", moved);
    } else {
        L("firchar: partial table write (%zu B) repaired - the unity pulse read back verified; the script route", moved);
    }
    return -1;
}

/* 206r3 (§29.12): the apply without the state write.  The boot reapply
 * tick applies the CURRENT state and must not touch the file - the
 * 206r2 loop's fir_apply(fv) rewrote the boot-time value on every
 * cycle, actively reverting the user's in-menu picks.
 * 206r4 (§29.13): personalities route through the kernel-table path
 * (above); the script stays for Standard's disengage and as the
 * automatic fallback whenever /dev/mem cannot be written.
 * VER 52 (the pre-flash review): callers hold fir_mx; both routes now
 * RETURN their real status - a failed cset/script is a failed apply
 * (the old code logged the status and returned 0 unconditionally,
 * leaving the state file claiming a personality that never engaged).
 * -2 = a cave cset RAN and failed: the driver cache's shape bits are
 * cleared, the caller must reconcile the saved DF shape (a plain -1
 * means nothing reached the chip at all). */
static int fir_apply_only(int i)
{
    if (i < 0 || i >= FIRCHARN) return -1;
    uint32_t t0 = now_ms();
    if (i != 0) {
        int rr = fir_kmem_route(i);
        if (rr == 0) return 0;
        if (rr == -2) return -2;
    }
    if (i != 0) L("firchar: /dev/mem route unavailable - the script fallback");
    if (fir_write_script(i) != 0) return -1;
    int st = sh("sh " MODDIR "/fir.sh");
    if (st != 0) {
        L("firchar: the script FAILED (status %d) - %s not engaged", st, firchar_name[i]);
        return -2;          /* the script's closing cave cset ran: shape bits moved - reconcile */
    }
    L("firchar: -> %s (script route, status %d, %u ms)", firchar_name[i], st, now_ms() - t0);
    return 0;
}

/* VER 52 (the pre-flash review): re-assert the SAVED Digital Filter shape.
 * The cave cset (value 8) clears the driver cache's reg-7 shape bits to
 * 000 - EVEN when every I2C write NACKed (the rails are down) - so any
 * apply that does not leave the programmable FIR engaged must put the
 * saved shape back or the next stream plays Fast Linear while the DF row
 * claims the user's pick.  saved 0..6 = the stock shape path (sets the
 * cache's shape bits, preserves the iir bits); 7 = NOS: the kernel's own
 * cave re-engages with the (restored) unity table and restores the
 * volumes itself; unknown/-1 = the IIR cave fallback (preserves whatever
 * shape bits the cache holds + restores all eight volumes).  The closing
 * 9+iir cave doubles as the volume restore and the iir re-assert. */
static void df_shape_reconcile(void)
{
    int saved = orig_get ? orig_get(33) : -1;
    char cmd[128];
    if (saved >= 0 && saved < NFILT && saved != 7) {
        snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER " %d", mixer_of[saved]);
        (void)sh(cmd);
    } else if (saved == 7) {
        /* VER 53: never fire the kernel cave while the kernel table is in
         * an unknown state - engage NOS through the raw script instead
         * (the unity pulse IS the NOS kernel; the cave would upload a
         * corrupt/personality table as "NOS"). */
        if (fir_kmem_dead) (void)nos_engage_script();
        else {
            (void)sh("amixer -q cset " MIXER " 8");
            return;                              /* the cave restores the volumes itself */
        }
    }
    snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER " %d", 9 + iir_state());
    (void)sh(cmd);
}

/* VER 54 (the third review round, issue 1): the STATE-AWARE failure
 * reconcile, shared by fir_apply's failed pick and the boot tick's
 * failed apply (issue 2).  Callers hold fir_mx.  Re-reads reg 37 (the
 * two-pass freshness-verified readback) BEFORE reconciling:
 *   - prev != 0 and reg37 == 5 VERIFIED: the previous character survived
 *     the failed apply - KEEP it (the state file goes back to prev; the
 *     row claims what plays).  The old unconditional stock-shape
 *     reconcile ran the stock DF path, which DISengages the
 *     programmable FIR (reg37 <- 0) and left the row claiming a
 *     character the chip stopped playing - the review's HIGH issue 1.
 *     Because rc == -2 means something RAN on the chip, the cave/script
 *     mutes (all eight volume regs) may be down - restore them through
 *     the IIRAPPLY cave alone (it never touches reg 37 or the shape
 *     bits, so the engaged character survives it).
 *   - reg37 == 0 VERIFIED: the chip IS on the built-in shape (the failed
 *     Standard script's raw reg37 <- 0 landed before it died, or a
 *     failed personality cave left it disengaged) - commit the row to
 *     Standard and reconcile the saved shape; claiming prev would lie.
 *   - neither verifies (rails down, NACK - no fresh readback line): the
 *     VER 53 behavior stands (rollback to prev + reconcile the saved
 *     shape + the volume restore): the chip is unreachable, the shape
 *     bits may have moved, and the give-up/budget logic owns the row. */
static void fir_failed_reconcile(int prev)
{
    if (prev != 0 && fir_verify_reg37(0x05)) {
        firchar_write(prev);              /* the state file currently holds the failed pick */
        char cmd[128];
        snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER " %d", 9 + iir_state());
        (void)sh(cmd);                    /* the volume/iir restore - never reg 37 / the shape bits */
        L("firchar: the failed apply left character %d ENGAGED (reg37=5 verified) - the state kept at %d, the stock-shape reconcile SKIPPED (it would disengage it)",
          prev, prev);
        return;
    }
    if (prev != 0 && fir_verify_reg37(0x00)) {
        firchar_write(0);                  /* the chip plays the built-in shape: the row says Standard */
        df_shape_reconcile();             /* the saved DF shape bits + the volume restore */
        L("firchar: the failed apply DISENGAGED character %d (reg37=0 verified) - the state to Standard, the saved shape reconciled (the row claims what plays)",
          prev);
        return;
    }
    firchar_write(prev);                   /* rollback: the row claims what played before the pick */
    df_shape_reconcile();                  /* the shape bits + the volume restore */
}

/* VER 53 (the second review round): the pick as ONE transaction under
 * fir_mx - state read, state write, apply, verify, and the failure
 * reconcile all happen inside a single lock hold (the VER 52 code
 * released the mutex between the verify and the reconcile, so a newer
 * pick landing in that window was stomped by the stale reconcile; and
 * the state file was written outside the lock entirely).
 * On failure the state file ROLLS BACK to the previous character: the
 * row must claim what actually plays.  A failed personality pick keeps
 * the chip on the old character (which the rollback re-claims) and
 * re-asserts the saved DF shape when a cave cset ran (rc -2/0: the
 * shape bits were cleared); a failed Standard pick keeps the character
 * (it never disengaged) and the reconcile doubles as the volume restore
 * if the script died mid-mute.  Standard's disengage is VERIFIED
 * (reg37 == 0) unless the saved filter is NOS - Standard-with-saved-NOS
 * legitimately ends with the kernel NOS engaged (reg37 = 5). */
static void fir_apply(int i)
{
    if (i < 0 || i >= FIRCHARN) return;
    pthread_mutex_lock(&fir_mx);
    int prev = firchar_state();
    firchar_write(i);                          /* the state file: the row title + boot reapply read it */
    int rc = fir_apply_only(i);
    int engaged;
    if (i == 0) {
        int saved = orig_get ? orig_get(33) : -1;
        engaged = (rc == 0) && fir_verify_reg37(saved == 7 ? 0x05 : 0x00);
    } else {
        engaged = (rc == 0) && fir_verify_engaged();
    }
    if (!engaged) {
        L("firchar: %s%s did NOT land (apply rc %d, prev %d) - the state-aware reconcile",
          i == 0 ? "Standard (disengage) " : "", rc, prev);
        if (rc == -2 || rc == 0)
            fir_failed_reconcile(prev);   /* a cave cset/script ran (or died mid-mute): the chip may have moved - re-read reg 37 and reconcile what is actually there */
        else
            firchar_write(prev);          /* nothing reached the chip: the row keeps claiming the previous character */
    }
    pthread_mutex_unlock(&fir_mx);
}

static const char16_t *firchar_entry_lbl(int i)
{
    static const char16_t *const e[FIRCHARN] = {
        u"Standard", u"NOS Pulse", u"NOS Mild", u"NOS Soft", u"ZOH", u"Deep Soft", u"HiBy Ref",
    };
    if (i < 0 || i >= FIRCHARN) return u"?";
    return e[i];
}

static const picker_inst_t fir_inst = { FIRCHARN, firchar_entry_lbl, firchar_state, fir_apply, 14 };

static void firchar_picker_case_worker(void)
{
    L("206: FIR char case dispatch -> the picker");
    if (picker_active) { L("206: already open - repeat dispatch ignored"); return; }
    if (!tr_lv || !tr_poked_adapter) { L("206: no lv/adapter yet - nothing to open"); return; }
    picker_open(&fir_inst);
}

/* build 206: row 15 Scrobbler worker (scrobbler_spec.md §2.2) - the reg-13
 * cycle shape: debounce, toggle the state file, apply live, refresh the
 * title.  Off = killall (fully stopped, zero wakeups); On = re-run S93
 * (idempotent: it re-checks the state file and starts nice -n 19). */
static void scrobble_case_worker(void)
{
    static uint32_t last_t;
    uint32_t now = now_ms();
    if (now - last_t < 300) return;
    last_t = now;
    int v = flag_state(MODDIR "/scrobble", 0) ^ 1;
    FILE *f = fopen(MODDIR "/scrobble", "w");
    if (f) { fprintf(f, "%d\n", v); fclose(f); }
    L("scrobble: row 15 -> %s", v ? "On" : "Off");
    int st = sh(v ? "killall scrobbled 2>/dev/null; /etc/init.d/S93_scrobbled start"
                  : "killall scrobbled 2>/dev/null");
    L("scrobble: apply status %d", st);
    if (orig_tv && tr_row_vg[15]) {
        void *tv = ((tr_getchild_t)TR_GET_CHILD)(tr_row_vg[15], 0);
        if (tv) orig_tv(tv, 3, scrobble_lbl[v], 1);
    }
}

static void picker_open(const picker_inst_t *inst);   /* forward */

static void picker_open(const picker_inst_t *inst)
{
    if (!tr_lv || !tr_poked_adapter) { L("v12.1: open refused - no lv/adapter yet"); return; }
    pk = inst;                               /* settings v1 §2.3: the instance owns the screen */
    picker_restore_row = inst->restore_row;
    int cur = inst->cur();
    if (cur < 0 || cur >= inst->n) cur = 0;
    L("v13: open: instance (restore row %d), %d entries, current index %d",
      inst->restore_row, inst->n, cur);
    picker_adapter_swap(1);
    picker_click_table_off();   /* the parallel row-1 dispatch must no-op while
                                   the picker owns the screen (v12.0 proved it
                                   fires regardless of the tail's return value) */
    tr_vmethod_t m94 = *(tr_vmethod_t *)((char *)tr_lv + 0x94);
    tr_vmethod_t m9c = *(tr_vmethod_t *)((char *)tr_lv + 0x9c);
    /* v12.9: plain rows.  The dispatcher wires STOCK per-row widgets for
     * rows < 9 (the bound: sltiu v0,s2,9 @ 0x4a6214) - v12.8's round proved
     * our fresh rows inherited them: the DSD-gain dialog hijacked the pick
     * (the stock row-2 widget handler, the same view-level path as the
     * balance dialog), and the stock value widgets rode along visually.
     * Poke the bound to 0 for the picker's lifetime - every row then takes
     * the generic viewgroup+title path (the one that builds the IIR row
     * daily: no stock widgets, the title from the live adapter).  The close
     * restores 9 before rebuilding the settings rows. */
    if (poke(TR_ROW_BOUND, TR_ROW_BOUND_0))
        L("v12.9: row-bound poke FAILED - picker rows will carry stock widgets");
    else
        L("v12.9: row bound -> 0 (all rows plain while the picker lives)");
    /* v12.7/v12.8: the refresh reuses CACHED row views - the LV's own
     * prep-list (lv+0x6c), matched BY ROW INDEX by FUN_0047c8c0.  v12.7's
     * log proof: the stock prep_list_clear call didn't reach this list
     * (zero row creates at the open, while the close's rebuild created
     * rows 0..6).  Invalidate the cached views directly so the getter
     * misses and set_adapter's refresh re-creates every row from the
     * swapped adapter slots. */
    picker_cache_clear(tr_lv);
    L("v12.5: m94=%p m9c=%p - calling set_adapter (the row rebuild)",
      (void *)(uintptr_t)m94, (void *)(uintptr_t)m9c);
    if (m94) m94(tr_lv, (int)(intptr_t)tr_poked_adapter);  /* rebuild rows from the swapped slots */
    L("v12.5: set_adapter returned - scroll home, then the selection");
    *(int *)((char *)tr_lv + 0xcc) = 0;                    /* v12.12: scroll first - stock's order */
    if (m9c) m9c(tr_lv, cur);                             /* highlight the current filter */
    L("v12.5: selection set - arming the tail");
    *(tr_vmethod_t *)((char *)tr_lv + 0x8c) = (tr_vmethod_t)picker_tail;
    picker_active = 1;
    picker_open_ms = now_ms();
    picker_enter_swallowed = 0;      /* v12.3: arm the opening-release guard */
    /* v12.10: wrap the screen router (outer VG +0x5c) so the picker's
     * ENTER/RETURN can't fire the stock per-selection activations or the
     * activity-level back.  The LV tail still sees every key first. */
    tr_outer_vg = NULL;
    tr_saved_router = NULL;
    void *inst2 = picker_cur_activity();
    if (inst2) {
        tr_outer_vg = *(void **)((char *)inst2 + 0x11c);
        if (tr_outer_vg) {
            tr_saved_router = *(tr_vmethod_t *)((char *)tr_outer_vg + 0x5c);
            *(tr_vmethod_t *)((char *)tr_outer_vg + 0x5c) = (tr_vmethod_t)picker_router_wrap;
            L("v12.10: screen router wrapped (outer=%p saved=%p)",
              tr_outer_vg, (void *)(uintptr_t)tr_saved_router);
        } else L("v12.10: no outer viewgroup - the router stays stock!");
    } else L("v12.10: no activity instance - the router stays stock!");
    L("v12.5: state armed - calling the screen repaint");
    picker_show();                           /* v12.4: the screen-level repaint */
    L("v12.1: picker open done");
}

static int picker_tail(void *lv, int event)
{
    int phase = event ? *(int *)(void *)((char *)event + 4) : -1;
    int code  = event ? *(int *)(void *)((char *)event + 8) : -1;
    int sel   = *(int *)((char *)lv + 0x74);
    if (code == 16 || code == 32)
        L("v12.1: picker key, code=%d phase=%d sel=%d", code, phase, sel);
    /* v12.0's lesson: the row-1 click dispatch fires in parallel and ignores
     * the tail's return value, so double-firing is prevented by neutralizing
     * the click TABLE (picker_open), not by returning handled here.  Acting
     * on the release only (the stock language-screen idiom, 0x4a55a0) keeps
     * the opening tap's tail deliveries - whichever phase arrives first -
     * from being mistaken for a pick. */
    if (phase != 2) return 0;
    /* v12.3: the opening tap's release.  v12.2 proved the press's
     * handled-return does NOT suppress it once the open has reconfigured
     * the LV mid-tap (the set_adapter call resets the tap state - the
     * release reached the fresh tail in both v12.1 and v12.2).  Swallow
     * exactly the first ENTER-release after an open; every later one is
     * a real pick.  The elapsed-ms in the log separates the opening
     * swallow from a swallowed real pick if some ordering ever skips the
     * opening release - one extra tap, harmless, and visible. */
    if (code == 16 && !picker_enter_swallowed) {
        picker_enter_swallowed = 1;
        L("v12.3: opening ENTER-release swallowed (%u ms after open)",
          now_ms() - picker_open_ms);
        return 1;
    }
    if (code == 16) {                          /* ENTER: apply + close */
        if (pk && sel >= 0 && sel < pk->n) pk->apply(sel);
        else L("v12.1: picker ENTER, sel=%d out of range - closing only", sel);
        picker_close(lv);
        return 1;
    }
    if (code == 32) {                          /* RETURN: close, no change */
        L("v12.1: picker RETURN - cancel");
        picker_close(lv);
        return 1;
    }
    return 0;
}

/* v12.1: entered from tr_case1_stub on the row-1 click dispatch - the open
 * point.  (v12.0 tried opening from the LV tail; the parallel dispatch
 * proved the tail's return value doesn't gate it, so the open moved here,
 * mirroring how stock opens the balance dialog from its own case.) */
static void picker_case_worker(void)
{
    L("v12.1: filter case dispatch -> the picker");
    if (picker_active) { L("v12.1: already open - repeat dispatch ignored"); return; }
    if (!tr_lv || !tr_poked_adapter) { L("v12.1: no lv/adapter yet - nothing to open"); return; }
    picker_open(&filt_inst);
}

/* settings v1 §2.3: row 10's ENTER opens the DPLL instance (same shape) */
static void dpll_picker_case_worker(void)
{
    L("v13: DPLL case dispatch -> the picker");
    if (picker_active) { L("v13: already open - repeat dispatch ignored"); return; }
    if (!tr_lv || !tr_poked_adapter) { L("v13: no lv/adapter yet - nothing to open"); return; }
    picker_open(&dpll_inst);
}

/* ---------------- settings v1.1: the DSD-Gain-style scale dialogs -----------
 * Rows 9 (IIR) and 10 (DPLL) move from cycle/sub-list to the stock "adjust"
 * dialog - the scale-with-values popup the DSD Gain row (settings-screen key
 * router case 2, 0x4a6e8c) and Channel Balance (case 8) open via
 * lg_adjust_dialog_create(0x4730e0).  Full decode (sota_report §V26 add.9):
 *
 *   lg_adjust_dialog_create(activity, type):
 *     dlg = lg_create_object(8, "lg_dialog_msg" @0x680c6c)
 *     (*(dlg+0x70))(dlg, build_fn, close_fn)     stores dlg+0x7c / dlg+0x80
 *     dlg+0x48 = a 0x88-byte struct (+0x80 = type -> tick image/table,
 *                                    +0x84 = step count)
 *     (*(dlg+0x5c))(dlg, activity, 0, 0xd2, 0x140, 0xf0)
 *         = 0x478e20: lg_dialog_init(dlg, act, x, y, w, h) -> a child window
 *           on the activity's window, content viewgroup at dlg+0x28, the
 *           dialog frame views (bg image 0x17), then CALLS the build_fn.
 *     (*(dlg+0x74))(dlg, key_fn)   = lg_view_set_key_listen(dlg+0x28, fn)
 *     (*(dlg+0x78))(dlg, ring_fn)  = lg_view_set_ring_listen(dlg+0x28, fn)
 *     lg_dialog_set_timeout(dlg, 3000)
 *
 *   build (stock 0x472d20): content bg = adjust\bg.png (image id 0xc3);
 *   ONE bar imageview (the type's 320x30 scale image, e.g. dsd_scale.png -
 *   ticks AND value text are drawn INTO the image) at (0,0); N pointer
 *   imageviews (adjust\pointer.png, 8x10) at x = tick_x - 3, y = 5; a value
 *   label textview (bg image id 0x91 = playing\menu\list_play1.png) at
 *   (5,5,44,20) whose +0x74 slot sets UTF-16 text.  The tick x tables:
 *   type 0 @0x686bbc (21), type 1 @0x686c10 (7: 0x38+40i), else @0x686c2c.
 *
 *   key (stock 0x472a60): phase 2 release: ENTER(0x10)/0x1000/0x2000/
 *   RETURN(0x20) -> (*(dlg+0x40))(dlg) (the default close 0x476fa0: flags
 *   the dialog, the list manager tears it down and calls the close_fn);
 *   PREV/NEXT (4/8) -> the move.  Phases 3/4 (repeat) also move.
 *
 *   move (stock 0x4725a0): per type clamp, store, APPLY LIVE, then the
 *   pointer-visibility update (0x472160: show ptr[value-1] and
 *   ptr[value+1], hide ptr[value] - steady state = all visible EXCEPT the
 *   current, the current shows the bar's own thin tick), the label text
 *   update (0x4723e0), lg_dialog_set_timeout(dlg, 3000).
 *
 * Our clone keeps the whole stock shape but with OUR step counts (4/5), OUR
 * scale bar images (theme1/adjust/iir_scale.png, dpll_scale.png - drawn by
 * mod/gen_scale_pngs.py in the exact dsd_scale.png style, values in the
 * image), OUR state/apply, and NO stock sysdata writes (DSD gain state is
 * never touched).  Everything is direct calls - ZERO binary patches.
 * Images load by PATH (lg_image_load 0x45e5e0 in path mode; the id->path
 * table @0x729344 is read-only in spirit and our files have no ids).
 * The close does NOT restart the activity (stock does, to repaint - that
 * would recreate the play-set adapter and lose our v12 poke); instead the
 * row title is refreshed through the proven TR_GET_CHILD/orig_tv idiom.
 */
#define LG_IMAGE_LOAD      0x45e5e0    /* (path, 0): path mode -> bitmap    */
#define LG_IMAGE_UNLOAD    0x45e660    /* (bitmap)                          */
#define LG_VW_SET_BG       0x476320    /* (view, bitmap)                     */
#define LG_VW_ADD_VIEW     0x476c20    /* (viewgroup, view)                 */
#define LG_VW_SET_VISIBLE  0x476680    /* (view, on) - bit1 of view+0x4c     */
#define LG_VW_REDRAW       0x4762c0    /* (view)                            */
#define LG_VW_RANGE2       0x4764c0    /* (view, x, y, w, h)                */
#define LG_DLG_SET_TIMEOUT 0x477580    /* (dialog, ms)                      */
#define LG_DLG_MSG_STR     0x680c6c    /* "lg_dialog_msg"                   */
#define LG_IMAGEVIEW_STR   0x680680    /* "lg_imageview"                    */
#define LG_TEXTVIEW_STR    0x680664    /* "lg_textview"                     */
#define LG_RING_PRED       0x472120    /* the stock dialog ring predicate   */
#define RES_PREFIX "z:\\litegui\\theme1\\adjust\\"

typedef struct {
    void *dlg;
    int row;                    /* 9 = IIR, 10 = DPLL                     */
    int n;                      /* 4 / 5 steps                            */
    int cur;                    /* current step index                     */
    void *bar;                  /* the scale-bar imageview                 */
    void *ptr[5];               /* the pointer imageviews                 */
    void *lbl;                  /* the value label textview                */
    void *bar_img, *ptr_img, *bg_img;   /* loaded bitmaps (unload on close)*/
} scale_t;
static scale_t sc;
static int scale_active;
static uint32_t scale_open_ms;

/* the pointer x tables = tick_x - 3 (stock: tick 59 -> pointer 56) */
static const int iir_ptr_x[4]  = { 56, 136, 216, 296 };
static const int dpll_ptr_x[5] = { 56, 116, 176, 236, 296 };
static const char16_t *const iir_box_lbl[4]  = { u"47.44", u"50", u"60", u"70" };
static const char16_t *const dpll_box_lbl[5] = { u"15", u"10", u"5", u"1", u"Off" };

/* the stock steady state: every pointer visible EXCEPT the current step
 * (the current position shows the bar's own thin tick - the stock notch).
 * Idempotent walk of all N (stock only touches the +-1 neighbors). */
static void scale_vis(void)
{
    for (int i = 0; i < sc.n; i++) {
        if (!sc.ptr[i]) continue;
        ((int (*)(void *, int))LG_VW_SET_VISIBLE)(sc.ptr[i], i != sc.cur);
        ((int (*)(void *))LG_VW_REDRAW)(sc.ptr[i]);
    }
}

static void scale_lbl_update(void)
{
    if (!sc.lbl) return;
    const char16_t *t = sc.row == 9 ? iir_box_lbl[sc.cur] : dpll_box_lbl[sc.cur];
    (*(tr_vmethod_t *)((char *)sc.lbl + 0x74))(sc.lbl, (int)(intptr_t)t);
    ((int (*)(void *))LG_VW_REDRAW)(sc.lbl);
}

/* live apply per step - the stock DSD move applies immediately */
static void scale_apply(void)
{
    char cmd[128];
    /* VER 54 (the third review round, issue 5): apply FIRST, commit the
     * state file only on success - a failed/NACKing cset no longer leaves
     * the row claiming a value the chip never got (the review's coherence
     * rule; the dialog pointer may move but the row title re-reads the
     * state at close). */
    if (sc.row == 9) {
        snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER " %d", 9 + sc.cur);
        int st = sh(cmd);
        if (st == 0) {
            FILE *f = fopen(MODDIR "/iir", "w");
            if (f) { fprintf(f, "%d\n", sc.cur); fclose(f); }
        }
        L("scale: IIR -> %s kHz (cset status %d%s)", iir_khz[sc.cur], st,
          st == 0 ? "" : " - the state file keeps the previous value");
    } else {
        int v = dpll_val[sc.cur];
        snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER_DPLL " %d", v);
        int st = sh(cmd);
        if (st == 0) {
            FILE *f = fopen(MODDIR "/dpll", "w");
            if (f) { fprintf(f, "%d\n", v); fclose(f); }
        }
        L("scale: DPLL -> %d (cset status %d%s)", v, st,
          st == 0 ? "" : " - the state file keeps the previous value");
    }
}

static void scale_move(int delta)
{
    int v = sc.cur + delta;
    if (v < 0 || v >= sc.n) {
        ((int (*)(void *, int))LG_DLG_SET_TIMEOUT)(sc.dlg, 3000);
        return;
    }
    sc.cur = v;
    scale_apply();
    scale_vis();
    scale_lbl_update();
    ((int (*)(void *, int))LG_DLG_SET_TIMEOUT)(sc.dlg, 3000);
}

/* the dialog's key listener.  Like every lg_view key listener it receives
 * (THE VIEW, event) - here the dialog's content VG; the DIALOG itself is the
 * view's data (lg_dialog_init's lg_view_set_data), which stock resolves as
 * *(view+0x20) before calling its +0x40 default close.  We keep sc.dlg. */
static int scale_key(void *view, void *ev)
{
    (void)view;
    int phase = *(int *)((char *)ev + 4);
    int code  = *(int *)((char *)ev + 8);
    if (phase == 2) {
        if (code == 16 || code == 0x1000 || code == 0x2000 || code == 32) {
            /* the opening ENTER's release arrives at the fresh listener
             * (the v12.3 lesson): swallow the first one after the open */
            if (code == 16 && now_ms() - scale_open_ms < 400) return 1;
            ((void (*)(void *)) * (void **)((char *)sc.dlg + 0x40))(sc.dlg);
            return 1;
        }
        if (code == 4 || code == 8) { scale_move(code == 4 ? -1 : 1); return 1; }
        return 1;
    }
    if (phase > 1 && phase < 5 && (code == 4 || code == 8)) {
        scale_move(code == 4 ? -1 : 1);
        return 1;
    }
    return 1;
}

/* the build callback: runs INSIDE the +0x5c open, after the window + frame
 * views exist.  Everything below is the stock 0x472d20 shape with our data. */
static int scale_build(void *dlg)
{
    (void)dlg;
    void *content = *(void **)((char *)sc.dlg + 0x28);
    if (!content) return -1;
    ((int (*)(void *, void *))LG_VW_SET_BG)(content, sc.bg_img);
    /* the bar: one imageview, our 320x30 scale image, at (0,0) */
    sc.bar = ((tr_create_obj_t)TR_CREATE_OBJ)(5, (const void *)(uintptr_t)LG_IMAGEVIEW_STR);
    if (sc.bar) {
        (*(tr_vmethod_t *)((char *)sc.bar + 0x64))(sc.bar, (int)(intptr_t)sc.bar_img);
        ((int (*)(void *, int, int, int, int))LG_VW_RANGE2)(sc.bar, 0, 0, 320, 30);
        ((int (*)(void *, void *))LG_VW_ADD_VIEW)(content, sc.bar);
        ((int (*)(void *))LG_VW_REDRAW)(sc.bar);
    }
    /* the pointers: imageview copies of adjust\pointer.png at the tick x - 3 */
    const int *px = sc.row == 9 ? iir_ptr_x : dpll_ptr_x;
    for (int i = 0; i < sc.n; i++) {
        void *p = ((tr_create_obj_t)TR_CREATE_OBJ)(5, (const void *)(uintptr_t)LG_IMAGEVIEW_STR);
        sc.ptr[i] = p;
        if (!p) continue;
        (*(tr_vmethod_t *)((char *)p + 0x64))(p, (int)(intptr_t)sc.ptr_img);
        ((int (*)(void *, int, int, int, int))LG_VW_RANGE2)(p, px[i], 5, 8, 10);
        ((int (*)(void *, void *))LG_VW_ADD_VIEW)(content, p);
        ((int (*)(void *, int))LG_VW_SET_VISIBLE)(p, 1);
    }
    /* the value label box: a textview with bg image id 0x91, at (5,5,44,20)
     * (the stock box from playing\menu\list_play1.png) */
    sc.lbl = ((tr_create_obj_t)TR_CREATE_OBJ)(5, (const void *)(uintptr_t)LG_TEXTVIEW_STR);
    if (sc.lbl) {
        (*(tr_vmethod_t *)((char *)sc.lbl + 0x80))(sc.lbl, 0x91);
        (*(int (**)(void *, int, int))((char *)sc.lbl + 0x78))(sc.lbl, 14, 14);
        (*(tr_vmethod_t *)((char *)sc.lbl + 0x7c))(sc.lbl, 1);
        ((int (*)(void *, int, int, int, int))LG_VW_RANGE2)(sc.lbl, 5, 5, 0x2c, 0x14);
        ((int (*)(void *, void *))LG_VW_ADD_VIEW)(content, sc.lbl);
    }
    scale_vis();
    scale_lbl_update();
    return 0;
}

/* the close callback (the framework calls it during the teardown) */
static int scale_close(void *dlg, int a, int b, int c)
{
    (void)dlg; (void)a; (void)b; (void)c;
    if (sc.bar_img)  ((void (*)(void *))LG_IMAGE_UNLOAD)(sc.bar_img);
    if (sc.ptr_img)  ((void (*)(void *))LG_IMAGE_UNLOAD)(sc.ptr_img);
    if (sc.bg_img)   ((void (*)(void *))LG_IMAGE_UNLOAD)(sc.bg_img);
    sc.bar_img = sc.ptr_img = sc.bg_img = 0;
    scale_active = 0;
    sc.dlg = 0;
    /* refresh the row title with the (possibly new) value - the stock
     * restarts the whole activity instead; we must not (the v12 adapter
     * poke would be lost with a fresh adapter instance) */
    if (orig_tv && tr_row_vg[sc.row]) {
        void *tv = ((tr_getchild_t)TR_GET_CHILD)(tr_row_vg[sc.row], 0);
        if (tv) orig_tv(tv, 3, row_label(sc.row), 1);
    }
    L("scale: closed (row %d, final step %d)", sc.row, sc.cur);
    return 0;
}

/* returns 1 if the dialog opened (the caller falls back to the old
 * cycle/picker behavior if not) */
static int scale_open(int row)
{
    if (scale_active) return 1;                 /* already open: swallow    */
    static uint32_t last_try;
    if (now_ms() - last_try < 400) return 0;    /* parallel-path debounce   */
    last_try = now_ms();
    void *act = picker_cur_activity();
    if (!act) { L("scale: no current activity"); return 0; }
    memset(&sc, 0, sizeof sc);
    sc.row = row;
    sc.n   = row == 9 ? 4 : 5;
    sc.cur = row == 9 ? iir_state() : dpll_cur();
    /* VER 52 (the pre-flash review): load ONLY the row's own bar image.
     * The old code always loaded iir_scale.png and then overwrote the
     * pointer for the DPLL row without unloading - a decoded-bitmap leak
     * on every DPLL-scale open (a 32 MB box). */
    static const char *const bar_png[2] = { RES_PREFIX "iir_scale.png", RES_PREFIX "dpll_scale.png" };
    sc.bar_img = ((void *(*)(const char *, int))LG_IMAGE_LOAD)(bar_png[row == 9 ? 0 : 1], 0);
    sc.ptr_img = ((void *(*)(const char *, int))LG_IMAGE_LOAD)(RES_PREFIX "pointer.png", 0);
    sc.bg_img  = ((void *(*)(const char *, int))LG_IMAGE_LOAD)(RES_PREFIX "bg.png", 0);
    if (!sc.bar_img || !sc.ptr_img || !sc.bg_img) {
        L("scale: image load FAILED (bar=%p ptr=%p bg=%p)", sc.bar_img, sc.ptr_img, sc.bg_img);
        if (sc.bar_img) ((void (*)(void *))LG_IMAGE_UNLOAD)(sc.bar_img);
        if (sc.ptr_img) ((void (*)(void *))LG_IMAGE_UNLOAD)(sc.ptr_img);
        if (sc.bg_img)  ((void (*)(void *))LG_IMAGE_UNLOAD)(sc.bg_img);
        return 0;
    }
    void *dlg = ((tr_create_obj_t)TR_CREATE_OBJ)(8, (const void *)(uintptr_t)LG_DLG_MSG_STR);
    if (!dlg) {
        L("scale: lg_create_object(lg_dialog_msg) FAILED");
        /* VER 52: unload on EVERY failure path - this one leaked all three */
        ((void (*)(void *))LG_IMAGE_UNLOAD)(sc.bar_img);
        ((void (*)(void *))LG_IMAGE_UNLOAD)(sc.ptr_img);
        ((void (*)(void *))LG_IMAGE_UNLOAD)(sc.bg_img);
        return 0;
    }
    sc.dlg = dlg;
    *(void **)((char *)dlg + 0x7c) = (void *)(uintptr_t)scale_build;
    *(void **)((char *)dlg + 0x80) = (void *)(uintptr_t)scale_close;
    *(void **)((char *)dlg + 0x48) = &sc;
    int rc = (*(int (**)(void *, void *, int, int, int, int))
              ((char *)dlg + 0x5c))(dlg, act, 0, 0xd2, 0x140, 0xf0);
    if (rc != 0) {
        L("scale: dialog open FAILED (%d) - unloading images", rc);
        ((void (*)(void *))LG_IMAGE_UNLOAD)(sc.bar_img);
        ((void (*)(void *))LG_IMAGE_UNLOAD)(sc.ptr_img);
        ((void (*)(void *))LG_IMAGE_UNLOAD)(sc.bg_img);
        sc.bar_img = sc.ptr_img = sc.bg_img = 0;
        sc.dlg = 0;
        return 0;
    }
    (*(tr_vmethod_t *)((char *)dlg + 0x74))(dlg, (int)(intptr_t)scale_key);
    (*(tr_vmethod_t *)((char *)dlg + 0x78))(dlg, (int)(intptr_t)(uintptr_t)LG_RING_PRED);
    ((int (*)(void *, int))LG_DLG_SET_TIMEOUT)(dlg, 3000);
    scale_active = 1;
    scale_open_ms = now_ms();
    L("scale: row %d opened (%d steps, cur %d, dlg %p)",
      row, sc.n, sc.cur, dlg);
    return 1;
}

/* v11.9: the row-9 activation handler.  The stock rows get theirs from the
 * screen's resource DSL (the 0x38 records register a per-row handler on the
 * row widget: row 1 = 0x4a6600, row 8 = the dialog case); row 9 was never
 * given one, which is why ENTER on it did nothing in every build - the
 * interceptor-side patches were never in the activation path for row 9.
 * tr_count installs this into the empty slot at screen-open. */
/* v11.12: the ENTER routing ends at the widget registration records:
 * the DSL record at 0x711318 (read at screen build) and the runtime
 * registry record at 0x77c258 both hold 0x4a6600 - and the rows' own
 * slots are byte-identical class defaults (v11.11 dumps).  Both slots
 * are in writable RW data.  Overwrite them with this wrapper: sel==9
 * -> the toggle worker; anything else -> the stock interceptor,
 * called through under its own t9-gp convention. */
/* settings v1 §2.2(5): one dispatch table for the five our-rows - the
 * ENTER paths (widget-record wrapper, wrapped interceptor, LV tail) all
 * land here.  Every worker is debounced or open-guarded, so the parallel
 * delivery paths firing together are safe (the row-9 precedent). */
static void row_enter_dispatch(int sel)
{
    if (scale_active) return;                   /* a scale dialog owns the screen */
    switch (sel) {
    case 9:  if (!scale_open(9)) iir_case_worker(); break;          /* scale 47.44/50/60/70, else cycle */
    case 10: if (!scale_open(10)) dpll_picker_case_worker(); break;  /* scale 15/10/5/1/Off, else sub-list */
    case 11: jit_case_worker(); break;
    case 12: dith_case_worker(); break;
    case 13: thd_case_worker(); break;
    case 14: firchar_picker_case_worker(); break;   /* build 206: the FIR character picker */
    case 15: scrobble_case_worker(); break;         /* build 206: the scrobbler toggle */
    default: break;
    }
}

static int row9_enter_wrap(void *a, void *b)
{
    int sel = tr_lv ? *(int *)((char *)tr_lv + 0x74) : -1;
    L("v11.12: widget dispatch, sel=%d", sel);
    if (sel >= 9 && sel <= 15) { row_enter_dispatch(sel); return 0; }
    return ((int (*)(void *, void *))0x4a6600)(a, b);
}

/* v11.3: the ENTER key path.  The listview's key handler (0x47e420, the
 * constructor's +0x60) handles NEXT/PREV (codes 0x30/0x31) itself and
 * passes every other key to the view's +0x90 key-listener slot; the pen
 * handler (0x47e4e0, +0x5c) passes to +0x8c - unused here: this device
 * has NO touchscreen, only MENU/RETURN/PREV/NEXT/ENTER.  The stock
 * interceptor 0x4a6600 is installed in one of those slots by the widget
 * machinery.  Wrap it: the IIR row (sel == 9) is handled directly (the
 * worker - no bound/case-table dependence at all), everything else goes
 * to the stock handler with the same self/event, under the same contract
 * 0x4a6600 itself uses (self->0x120 = the listview, sel at lv+0x74). */
static tr_vmethod_t tr_orig_enter;

static int wrap_enter(void *self, void *event)
{
    void *lvx = *(void **)((char *)self + 0x120);
    int sel = lvx ? *(int *)((char *)lvx + 0x74) : -1;
    L("v11.3: ENTER fired, sel=%d", sel);
    if (sel >= 9 && sel <= 15) { row_enter_dispatch(sel); return 0; }
    return tr_orig_enter(self, (int)(intptr_t)event);
}

/* v11.5: selection tracker.  The listview's +0xa0 slot (0x47ca00) returns
 * lv+0x74 and is called by the framework's draw/select paths; wrapping it
 * and logging only CHANGES gives the navigation story (PREV/NEXT -> the
 * movers -> sel N).  Together with the worker's entry line this pins the
 * exact stage where the ENTER-on-row-9 chain breaks: sel never 9, or
 * sel 9 but the dispatch never reaches the trampoline, or the trampoline
 * reached but the worker dies inside. */
static tr_vmethod_t tr_orig_getsel;
static int tr_last_sel = -999;

static int wrap_getsel(void *self, int arg)
{
    int sel = tr_orig_getsel(self, arg);
    if (sel != tr_last_sel) {
        tr_last_sel = sel;
        L("v11.5: sel -> %d", sel);
    }
    return sel;
}

/* v11.15/v11.16: THE key tail.  The LV's key handler (0x47e4e0) ends with
 * `if (lv->0x8c == 0) return 0; return (lv->0x8c)(lv, event);` and the
 * v11.3 hunt proved +0x8c is NULL on this screen - that NULL was the
 * silent drop for row 9's ENTER.  v11.15 installed this pass-through and
 * the on-device log proved BOTH halves: ENTER at row 9 reaches the worker
 * (the routing problem is SOLVED), but the delivery contract is wider
 * than assumed - the tail sees BOTH the press and the release of every
 * key, and the movers (code 8) fall into it too, AFTER updating lv+0x74
 * to the new selection.  So v11.15 toggled twice per tap (press -> 50
 * kHz, release -> back) and again on NEXT arriving at row 9 and on
 * RETURN - "kinda works, flips back after a second".
 * The gate: act only on the ENTER press - translated code 16, sel 9,
 * and the raw-key wrapper's enter-down flag (set in the same input
 * thread a moment earlier, strict 1:1 in the log).  Everything else
 * returns 0 = the stock decline, so the framework's chain (and the
 * filter row's proven path) is unchanged.
 * v11.17: the v11.16 dword dumps decoded the event struct - +0 a tick,
 * +4 the phase word (1 = press, 2 = release, unanimous across every
 * observed ENTER pair), +8 the code, +c a constant - so the gate now
 * reads the event's own phase word (self-contained, no cross-thread
 * dependency) and the raw-key flag stays only as a logged cross-check.
 * Logging is trimmed to the interesting deliveries: ENTER anywhere,
 * and anything at row 9. */
static int lv_passthru(void *lv, int event)
{
    int code  = event ? *(int *)(void *)((char *)event + 8) : -1;
    int phase = event ? *(int *)(void *)((char *)event + 4) : -1;
    int sel   = *(int *)((char *)lv + 0x74);
    if (picker_close_pending) {   /* v12.1: restore the click table only after
                                     the closing tap's parallel dispatch drained */
        picker_click_table_on();
        picker_close_pending = 0;
    }
    if (code == 16 || (sel >= 9 && sel <= 15))
        L("v11.17: LV pass-through, code=%d sel=%d phase=%d enter=%d",
          code, sel, phase, tr_enter_down);
    if (code == 16 && phase != (tr_enter_down ? 1 : 2))
        L("v11.17: phase/enter MISMATCH - event word and raw trace disagree");
    /* v12.2: swallow the filter row's ENTER *release*.  The open lives on
     * the parallel case dispatch (which ignores tail return values -
     * v12.0/v12.1 both proved it fires regardless), but the opening tap's
     * release must never reach the freshly-installed picker tail: v12.1's
     * log shows it arrive as code=16/phase=2 and self-pick the CURRENT
     * filter (open -> "pick 0" -> apply-the-same -> close, all inside one
     * frozen tap - "clicking did nothing, filter didn't switch").
     * Returning handled on the PRESS suppresses the release's tail
     * delivery (v12.0-proven) while the dispatch still opens the picker
     * (v12.1-proven) - so the opening tap lands entirely in the open path
     * and nothing self-picks, in every dispatch/tail ordering. */
    if (scale_active) return 1;    /* settings v1.1: the scale dialog owns the keys */
    if (code == 16 && sel == 1 && !picker_active && phase == 1) return 1;
    /* settings v1 §2.2(5): all five our-rows act on the ENTER press through
     * the shared dispatch (row 10's worker is open-guarded, so the parallel
     * widget/click paths re-firing it after the open are harmless).  The
     * release falls through; an opened picker swaps the tail (picker_tail),
     * whose v12.3 opening-release swallow covers the rest.
     * build 206: rows 9..15 (the FIR char picker at 14 and the scrobbler
     * toggle at 15 join the club; both workers are debounced/open-guarded). */
    if (code == 16 && sel >= 9 && sel <= 15 && phase == 1) { row_enter_dispatch(sel); return 0; }
    return 0;
}

/* create-path block @ 0x4a6170..0x4a6180; delay slot 0x4a6184 (move s3,v0) stays.
 * tr_create(a0 = s2 = row index, a1 = s1 = the LISTVIEW).
 * v11.11: when row 9's view is created, rows 1 and 8 (created earlier in
 * the loop) are the donors - the v11.10 install ran at the count fetch,
 * which fires BEFORE the creates (r9 was still nil).  Here the row-9
 * view exists and the donors are populated: dump the three rows'
 * absolute handler slots and install our activation handler into every
 * slot where rows 1 AND 8 both hold app-code (the DSL-registered
 * activation slots, as distinct from framework class defaults). */
static void *tr_create(int row, void *listview)
{
    (void)listview;
    tr_cur_row = row;
    void *vg = ((tr_create_obj_t)TR_CREATE_OBJ)(5, (const void *)TR_VGROUP_STR);
    if (row >= 0 && row < 16) tr_row_vg[row] = vg;
    if (row >= 9 && vg) {         /* settings v1 §2.2(5): every our-row gets the handler */
        void *v1 = tr_row_vg[1], *v8 = tr_row_vg[8];
        if (v1 && v8) {
            static const int offs[] = { 0x38, 0x3c, 0x50, 0x54, 0x58,
                0x5c, 0x60, 0x88, 0x8c, 0x90 };
#if !DPSMOD_FINAL
            void *vs[3] = { v1, v8, vg };
            for (int r = 0; r < 3; r++) {
                char buf[192]; int n = 0;
                for (unsigned k = 0; k < sizeof offs / sizeof *offs; k++) {
                    uint32_t w = *(uint32_t *)((char *)vs[r] + offs[k]);
                    if (w >= 0x400000 && w < 0x700000)
                        n += snprintf(buf + n, sizeof buf - n,
                                      " %02x=%08x", offs[k], w);
                }
                buf[n] = 0;
                L("v11.11: row%d slots:%s", r == 0 ? 1 : (r == 1 ? 8 : row), buf);
            }
#endif
            int installed = 0;
            for (unsigned k = 0; k < sizeof offs / sizeof *offs; k++) {
                uint32_t a = *(uint32_t *)((char *)v1 + offs[k]);
                uint32_t b = *(uint32_t *)((char *)v8 + offs[k]);
                uint32_t c = *(uint32_t *)((char *)vg + offs[k]);
                if (a >= 0x480000 && a < 0x4c0000 &&
                    b >= 0x480000 && b < 0x4c0000 &&
                    !(c >= 0x480000 && c < 0x4c0000)) {
                    *(uint32_t *)((char *)vg + offs[k]) =
                        (uint32_t)(uintptr_t)row9_enter_wrap;
                    installed++;
                    L("v11.11: row%d +%02x = our handler (r1=%08x r8=%08x)",
                      row, offs[k], a, b);
                }
            }
            if (!installed)
                L("v11.11: no common app-code slot in rows 1+8 - see the dumps");
        } else {
            L("v11.11: donors missing at row%d create (r1=%p r8=%p)", row, v1, v8);
        }
    }
    if (tr_tv < 400) L("TRACE create: row=%d vg=%p", row, vg);
    return vg;
}

/* label-provider call @ 0x4a61e4..0x4a61f0; delay 0x4a61f4 (move s5,v0) stays.
 * tr_lbl(a0 = s1 = the LISTVIEW); the row comes from tr_create's sequence.
 * After the poke, m = tr_wrap_lbl, so row 9 is ours already. */
static void *tr_lbl(void *lv, int unused)
{
    (void)unused;
    void *adapter = *(void **)((char *)lv + 0x68);
    tr_vmethod_t m = *(tr_vmethod_t *)((char *)adapter + 0x2c);
    return (void *)(uintptr_t)m(adapter, tr_cur_row);
}

/* adapter count call @ 0x47d380..0x47d388; a0 = the LISTVIEW on entry.
 * Identifies the play-settings list by its first row label ("Up..."), then
 * POKES the adapter object once: +0x30 -> tr_wrap_cnt (orig+1), +0x2c ->
 * tr_wrap_lbl (row 9 = the IIR title).  One poke covers every consumer:
 * the create loop builds 10 rows, the scroll/selection math sees 10, and
 * the dispatcher's own m0x2c(9) label fetch is safe.
 *
 * v13 (2026-12-17, report §29.7): the re-poke guard now verifies the
 * SLOTS, not the object pointer.  on_create (FUN_004a7020) rebuilds the
 * play-settings adapter on EVERY entry to the screen (lg_list_create(9,
 * 0x208) filled from play_set.ini) and backing out EXITS the activity -
 * the fresh adapter routinely lands at the same heap address as the
 * previous one, and the old identity check (adapter != tr_poked_adapter)
 * then SKIPPED the re-poke: the fresh object kept its STOCK slots, so
 * the movers/select (which call the +0x30 slot raw: 0x47e320 / 0x47d7c0
 * / 0x47d560) wrapped and scrolled at 9 rows while the refresh (through
 * THIS hook) still reported 14.  PREV on row 0 wrapped to row 8 with the
 * window at rows 2..8 - "the last row is Channel Balance" - and the
 * custom rows became unreachable, sticky across re-entry because every
 * rebuild repeated the same-address skip.  The slot check re-pokes
 * whenever the slots are not ours (fresh adapter, same-address rebuild,
 * or any slot reset), and the LV-side installs are idempotent (the
 * getsel wrap can never chain onto itself). */
static int tr_count(void *lv)
{
    void *adapter = *(void **)((char *)lv + 0x68);
    tr_vmethod_t cnt = *(tr_vmethod_t *)((char *)adapter + 0x30);
    tr_vmethod_t lbl = *(tr_vmethod_t *)((char *)adapter + 0x2c);
    int n = cnt(adapter, 0);
    if (n == 9) {
        const uint16_t *s = (const uint16_t *)(void *)lbl(adapter, 0);
        if (s && s[0] == u'U' && s[1] == u'p') {
            if (cnt != (tr_vmethod_t)tr_wrap_cnt) {
                tr_poked_adapter = adapter;
                tr_orig_cnt = cnt;
                tr_orig_lbl = lbl;
                *(tr_vmethod_t *)((char *)adapter + 0x30) = (tr_vmethod_t)tr_wrap_cnt;
                *(tr_vmethod_t *)((char *)adapter + 0x2c) = (tr_vmethod_t)tr_wrap_lbl;
                L("v13: adapter slots poked (count -> 14, rows 9..13 ours)");
                tr_lv = lv;
                /* v11.5 (idempotent in v13): wrap the listview's
                 * get-selection slot (+0xa0, 0x47ca00) to log selection
                 * changes - only when it is not already ours. */
                if (*(tr_vmethod_t *)((char *)lv + 0xa0) != (tr_vmethod_t)wrap_getsel) {
                    tr_orig_getsel = *(tr_vmethod_t *)((char *)lv + 0xa0);
                    *(tr_vmethod_t *)((char *)lv + 0xa0) = (tr_vmethod_t)wrap_getsel;
                }
                /* v11.15 (idempotent in v13): install the pass-through into
                 * the LV's +0x8c decline slot - every key the LV declines
                 * (ENTER!) now reaches us with the selection one field away.
                 * The picker swaps this slot while it is open (picker_tail),
                 * but a re-poke can never run then: the picker slots make
                 * the count read 8, not 9. */
                *(tr_vmethod_t *)((char *)lv + 0x8c) = (tr_vmethod_t)lv_passthru;
                L("v11.15: LV +0x8c pass-through installed");
                /* v11.3: hunt the key-listener slot holding the stock
                 * interceptor 0x4a6600 and wrap it.  lg_view_set_key_listen
                 * (0x476460) stores into view->0x5c; the listview's own
                 * +0x5c (0x47e4e0) consumes PREV/NEXT (codes 4/8) and
                 * passes other keys to +0x8c.  This device has NO
                 * touchscreen: ENTER is the only activation, so wherever
                 * the widget machinery installed 0x4a6600, wrap_enter
                 * handles sel==9 directly and passes everything else to
                 * the stock handler under its own self->0x120 contract.
                 * v13: a slot already holding wrap_enter counts as wrapped
                 * (the rebuilt-screen re-poke must not log a false miss). */
                void *pa = *(void **)((char *)lv + 0x44);
                void *cand[6][2] = {
                    { lv, (void *)0x8c }, { lv, (void *)0x90 }, { lv, (void *)0x5c },
                    { pa, (void *)0x5c }, { pa, (void *)0x8c }, { pa, (void *)0x90 },
                };
                L("v11.3: slot hunt pa=%p: lv(5c=%p 8c=%p 90=%p) pa(5c=%p 8c=%p 90=%p)",
                  pa,
                  *(void **)((char *)lv + 0x5c), *(void **)((char *)lv + 0x8c),
                  *(void **)((char *)lv + 0x90),
                  pa ? *(void **)((char *)pa + 0x5c) : 0,
                  pa ? *(void **)((char *)pa + 0x8c) : 0,
                  pa ? *(void **)((char *)pa + 0x90) : 0);
                int wrapped = 0;
                for (int i = 0; i < 6 && !wrapped; i++) {
                    if (!cand[i][0]) continue;
                    void **slot = (void **)((char *)cand[i][0] + (int)(intptr_t)cand[i][1]);
                    if (*slot == (void *)0x4a6600) {
                        tr_orig_enter = *(tr_vmethod_t *)slot;
                        *(tr_vmethod_t *)slot = (tr_vmethod_t)wrap_enter;
                        wrapped = 1;
                        L("v11.3: interceptor wrapped (obj=%p off=%#x)",
                          cand[i][0], (int)(intptr_t)cand[i][1]);
                    } else if (*slot == (void *)(intptr_t)(tr_vmethod_t)wrap_enter) {
                        wrapped = 1;   /* already ours from an earlier poke */
                    }
                }
                if (!wrapped) L("v11.3: interceptor slot not found - see the hunt line");
            }
            n = 16;
            L("TRACE count: play-settings list -> 16 rows (build 206)");
        }
    }
    return n;
}

/* v12.1: the Digital Filter case is OURS.  The v12.0 round proved the
 * row-1 click dispatch fires in PARALLEL with the LV +0x8c tail and ignores
 * its return value (the tail's handled-return swallowed the release but the
 * stock cycle still ran) - so the open belongs HERE, on the case path,
 * exactly the way stock opens the balance dialog from its case.  The stub
 * enters the picker worker, restores the app gp, and exits through the
 * interceptor's return-0 epilogue.  The stock cycle (0x4a685c) is never
 * reached - the cycler is fully replaced by the picker, per the user's
 * design pick.  (v11.6 history: this stub first logged-and-continued to
 * the stock case to prove the dispatch was live.) */
extern void tr_case1_stub(void);
__asm__(
    ".set noreorder\n"
    ".globl tr_case1_stub\n"
    "tr_case1_stub:\n"
    "lui  $t9, 0\n"                     /* patched at init: %hi(picker_case_worker) */
    "ori  $t9, $t9, 0\n"                /* patched at init: %lo(picker_case_worker) */
    "jalr $t9\n"
    "nop\n"
    "lui  $gp, 0x77\n"                  /* restore the app's gp (0x772060) */
    "addiu $gp, $gp, 0x2060\n"
    "lui  $t9, 0x4a\n"                  /* the interceptor's return-0 epilogue */
    "ori  $t9, $t9, 0x6688\n"
    "jr   $t9\n"
    "nop\n"
    ".set reorder\n"
);

/* v11.7: row 9 gets the SAME detour pattern that just proved itself on
 * row 1 - a stub entered via the (now proven) dispatch, which logs, then
 * calls the worker DIRECTLY (no trampoline indirection), then exits
 * through the interceptor's return-0 epilogue.  Row 8 gets a bare
 * logging stub as the control for the middle rows.  If the dispatch
 * fires for 9 at all, this toggles. */
extern void tr_case9_stub(void);
__asm__(
    ".set noreorder\n"
    ".globl tr_case9_stub\n"
    "tr_case9_stub:\n"
    "lui  $t9, 0\n"                     /* patched at init: %hi(tr_case9_log) */
    "ori  $t9, $t9, 0\n"                /* patched at init: %lo(tr_case9_log) */
    "jalr $t9\n"
    "nop\n"
    "lui  $t9, 0\n"                     /* patched at init: %hi(iir_case_worker) */
    "ori  $t9, $t9, 0\n"                /* patched at init: %lo(iir_case_worker) */
    "jalr $t9\n"
    "nop\n"
    "lui  $gp, 0x77\n"                  /* restore the app's gp */
    "addiu $gp, $gp, 0x2060\n"
    "lui  $t9, 0x4a\n"                  /* the interceptor's return-0 epilogue */
    "ori  $t9, $t9, 0x6688\n"
    "jr   $t9\n"
    "nop\n"
    ".set reorder\n"
);

extern void tr_case8_stub(void);
__asm__(
    ".set noreorder\n"
    ".globl tr_case8_stub\n"
    "tr_case8_stub:\n"
    "lui  $t9, 0\n"                     /* patched at init: %hi(tr_case8_log) */
    "ori  $t9, $t9, 0\n"                /* patched at init: %lo(tr_case8_log) */
    "jalr $t9\n"
    "nop\n"
    "lui  $gp, 0x77\n"
    "addiu $gp, $gp, 0x2060\n"
    "lui  $t9, 0x4a\n"
    "ori  $t9, $t9, 0x6688\n"
    "jr   $t9\n"
    "nop\n"
    ".set reorder\n"
);

/* settings v1 §2.2: rows 10..13 - one stub per row, the worker pointer patched
 * at init (row_init), the app gp restored and the exit through the
 * interceptor's return-0 epilogue: the proven case9 shape. */
#define TR_CASE_STUB_ASM(name) \
    __asm__(".set noreorder\n"                  \
            ".globl " name "\n"                 \
            name ":\n"                         \
            "lui  $t9, 0\n"                     /* patched at init: %hi(worker) */ \
            "ori  $t9, $t9, 0\n"                /* patched at init: %lo(worker) */ \
            "jalr $t9\n"                       \
            "nop\n"                            \
            "lui  $gp, 0x77\n"                 /* restore the app's gp */ \
            "addiu $gp, $gp, 0x2060\n"          \
            "lui  $t9, 0x4a\n"                  /* the interceptor's return-0 epilogue */ \
            "ori  $t9, $t9, 0x6688\n"           \
            "jr   $t9\n"                       \
            "nop\n"                            \
            ".set reorder\n")

extern void tr_case10_stub(void); TR_CASE_STUB_ASM("tr_case10_stub");
extern void tr_case11_stub(void); TR_CASE_STUB_ASM("tr_case11_stub");
extern void tr_case12_stub(void); TR_CASE_STUB_ASM("tr_case12_stub");
extern void tr_case13_stub(void); TR_CASE_STUB_ASM("tr_case13_stub");
/* build 206: rows 14 (FIR char picker) and 15 (scrobbler toggle) - same shape */
extern void tr_case14_stub(void); TR_CASE_STUB_ASM("tr_case14_stub");
extern void tr_case15_stub(void); TR_CASE_STUB_ASM("tr_case15_stub");

static void tr_case9_log(void)
{
    L("v11.7: ROW-9 DISPATCH REACHED - the sel=9 case is entered");
}

static void tr_case8_log(void)
{
    L("v11.7: ROW-8 DISPATCH REACHED (the bound passes for 8)");
}

/* v11.8: full interceptor instrumentation.  Two detour stubs cover the
 * two exits of the bound check:
 *   - the dispatch head (0x4a66ac/b0/b4, sel < bound): tr_stub_dispatch
 *     replays `move s3,v0`, logs the dispatched sel, sets v0 = our table
 *     and continues the dispatch at 0x4a66bc (s0 already scaled by the
 *     delay-slot sll at 0x4a66b8).
 *   - the reject path (0x4a6684/88/8c, sel >= bound: the epilogue head):
 *     tr_stub_reject replays gp/v0, logs the declined sel, restores ra
 *     (the logger clobbers it) and continues the epilogue at 0x4a6694.
 * Together: every interceptor entry is now either logged as dispatched
 * or logged as rejected - the missing middle of the ENTER story. */
static void tr_dispatch_log(void)
{
    int sel = tr_lv ? *(int *)((char *)tr_lv + 0x74) : -1;
    L("v11.8: DISPATCH sel=%d (the bound passed, our table entered)", sel);
}

static void tr_reject_log(void)
{
    int sel = tr_lv ? *(int *)((char *)tr_lv + 0x74) : -1;
    L("v11.8: BOUND-REJECT sel=%d (the interceptor ran but declined)", sel);
}

extern void tr_stub_dispatch(void);
__asm__(
    ".set noreorder\n"
    ".globl tr_stub_dispatch\n"
    "tr_stub_dispatch:\n"
    "move $s3, $v0\n"                   /* replay the replaced 0x4a66ac */
    "lui  $t9, 0\n"                     /* patched: %hi(tr_dispatch_log) */
    "ori  $t9, $t9, 0\n"                /* patched: %lo */
    "jalr $t9\n"
    "nop\n"
    "lui  $v0, 0\n"                     /* patched: %hi(my_click_table) */
    "ori  $v0, $v0, 0\n"                /* patched: %lo */
    "lui  $t9, 0x4a\n"                  /* continue the dispatch: 0x4a66bc */
    "ori  $t9, $t9, 0x66bc\n"
    "jr   $t9\n"
    "nop\n"
    ".set reorder\n"
);

extern void tr_stub_reject(void);
__asm__(
    ".set noreorder\n"
    ".globl tr_stub_reject\n"
    "tr_stub_reject:\n"
    "lw   $gp, 0x18($sp)\n"            /* replay the replaced 0x4a6684 */
    "move $v0, $zero\n"                 /* replay the replaced 0x4a6688 */
    "lui  $t9, 0\n"                     /* patched: %hi(tr_reject_log) */
    "ori  $t9, $t9, 0\n"                /* patched: %lo */
    "jalr $t9\n"
    "nop\n"
    "lw   $gp, 0x18($sp)\n"            /* the logger set its own gp - restore */
    "lw   $ra, 0x34($sp)\n"            /* replay the replaced 0x4a668c */
    "lui  $t9, 0x4a\n"                  /* continue the epilogue: 0x4a6694 */
    "ori  $t9, $t9, 0x6694\n"
    "jr   $t9\n"
    "nop\n"
    ".set reorder\n"
);

static struct patch row_patches[] = {
    /* create block: tr_create(row, listview) */
    { 0x4a6170, 0x8f8580c8, 0 },                    /* lui  t9,%hi(tr_create) */
    { 0x4a6174, 0x8f998324, 0 },                    /* ori  t9,%lo(tr_create) */
    { 0x4a6178, 0x24040005, 0x02402021 },            /* move a0,s2 (row) */
    { 0x4a617c, 0x24a515c8, 0x02202821 },            /* move a1,s1 (listview) */
    { 0x4a6180, 0x0320f809, 0x0320f809 },            /* jalr t9 (anchor) */
    { 0x4a6184, 0x00409821, 0x00409821 },            /* delay: move s3,v0 (anchor) */
    /* label block: tr_lbl(listview, ...) */
    { 0x4a61e4, 0x8e240068, 0 },                    /* lui  t9,%hi(tr_lbl) */
    { 0x4a61e8, 0x02402821, 0 },                    /* ori  t9,%lo(tr_lbl) */
    { 0x4a61ec, 0x8c99002c, 0x02202021 },            /* move a0,s1 (listview) */
    { 0x4a61f0, 0x0320f809, 0x0320f809 },            /* jalr t9 (anchor) */
    { 0x4a61f4, 0x0040a821, 0x0040a821 },            /* delay: move s5,v0 (anchor) */
    /* count call: tr_count(listview) */
    { 0x47d380, 0x8c840068, 0 },                    /* lui  t9,%hi(tr_count) */
    { 0x47d384, 0x8c990030, 0 },                    /* ori  t9,%lo(tr_count) */
    { 0x47d388, 0x0320f809, 0x0320f809 },            /* jalr t9 (anchor) */
    { 0x47d38c, 0x00000000, 0x00000000 },            /* nop delay (anchor) */
    /* click bound: rows 0..15 (build 206: sltiu v1,s0,16 = 0x2e030010) */
    { 0x4a667c, 0x2e030008, 0x2e030010 },           /* sltiu v1,s0,8 -> 16 */
    /* v11.9: back to the v11.7 dispatch (in-app, correct gp) - the v11.8
     * dispatch-head stub crashed (the continuation needs the app's gp
     * for the gp-relative table entries; the stub had the .so's).  The
     * question it answered stands: the interceptor only ever runs for
     * the filter row - ENTER activation is per-row via widget handlers
     * registered by the resource DSL's 0x38 records, and row 9 has
     * none.  The fix is the row-9 view slot, below. */
    { 0x4a66b0, 0x8f828160, 0 },                    /* lw v0,GOT -> lui v0,%hi(my_click_table) */
    { 0x4a66b4, 0x00108080, 0 },                    /* sll s0,s0,2 -> ori v0,%lo */
    { 0x4a66b8, 0x24425274, 0x00108080 },            /* addiu -> sll s0,s0,2  (KEEP) */
    { 0x4a66bc, 0x00508021, 0x00508021 },            /* addu s0,v0,s0 (anchor) */
    { 0x4a66c0, 0x8e020000, 0x8e020000 },            /* lw   v0,(s0)  (anchor) */
    { 0x4a66c4, 0x005c1021, 0x005c1021 },            /* addu v0,v0,gp (anchor) */
};

static void row_init(void)
{
    uint32_t fc = (uint32_t)(uintptr_t)tr_create;
    uint32_t fl = (uint32_t)(uintptr_t)tr_lbl;
    uint32_t fn = (uint32_t)(uintptr_t)tr_count;
    row_patches[0].repl = 0x3c190000 | (fc >> 16);
    row_patches[1].repl = 0x37390000 | (fc & 0xffff);
    row_patches[6].repl = 0x3c190000 | (fl >> 16);
    row_patches[7].repl = 0x37390000 | (fl & 0xffff);
    row_patches[11].repl = 0x3c190000 | (fn >> 16);
    row_patches[12].repl = 0x37390000 | (fn & 0xffff);
    uint32_t tbl = (uint32_t)(uintptr_t)my_click_table;
    /* v11.9: back to the v11.7 in-app dispatch (correct gp - the v11.8
     * stub jumped back with the .so's gp and crashed on the gp-relative
     * table entries).  The interceptor only serves the filter row; the
     * row activation is per-row via the resource DSL's widget handlers,
     * so the row-9 fix is the view-slot handler (tr_count). */
    row_patches[16].repl = 0x3c020000 | (tbl >> 16);      /* lui v0 */
    row_patches[17].repl = 0x34420000 | (tbl & 0xffff);   /* ori v0,v0 */
    /* row_patches[18] (the sll delay slot) keeps its initializer value. */
    for (int i = 0; i < 8; i++)
        my_click_table[i] = *(uint32_t *)(TR_STK_CASES + i * 4);
    /* v12.1: the filter case -> the picker worker (the stock cycle replaced) */
    {
        uint32_t f1 = (uint32_t)(uintptr_t)picker_case_worker;
        if (poke((uint32_t)(uintptr_t)tr_case1_stub,
                 0x3c190000 | (f1 >> 16)) ||
            poke((uint32_t)(uintptr_t)tr_case1_stub + 4,
                 0x37390000 | (f1 & 0xffff))) {
            L("v11.6: case1 stub poke failed");
            return;
        }
        my_click_table[1] = (uint32_t)(uintptr_t)tr_case1_stub - GP_APP;
    }
    /* v11.7: rows 8 and 9 through the same proven stub pattern */
    {
        uint32_t f9l = (uint32_t)(uintptr_t)tr_case9_log;
        uint32_t f9w = (uint32_t)(uintptr_t)iir_case_worker;
        uint32_t f8l = (uint32_t)(uintptr_t)tr_case8_log;
        if (poke((uint32_t)(uintptr_t)tr_case9_stub,
                 0x3c190000 | (f9l >> 16)) ||
            poke((uint32_t)(uintptr_t)tr_case9_stub + 4,
                 0x37390000 | (f9l & 0xffff)) ||
            poke((uint32_t)(uintptr_t)tr_case9_stub + 16,
                 0x3c190000 | (f9w >> 16)) ||
            poke((uint32_t)(uintptr_t)tr_case9_stub + 20,
                 0x37390000 | (f9w & 0xffff)) ||
            poke((uint32_t)(uintptr_t)tr_case8_stub,
                 0x3c190000 | (f8l >> 16)) ||
            poke((uint32_t)(uintptr_t)tr_case8_stub + 4,
                 0x37390000 | (f8l & 0xffff))) {
            L("v11.7: row stub pokes failed");
            return;
        }
        my_click_table[8] = (uint32_t)(uintptr_t)tr_case8_stub - GP_APP;
        my_click_table[9] = (uint32_t)(uintptr_t)tr_case9_stub - GP_APP;
    }
    /* settings v1 §2.2: rows 10..13 through the same proven stub pattern */
    {
        static void (*const nr_stub[6])(void) = {
            tr_case10_stub, tr_case11_stub, tr_case12_stub, tr_case13_stub,
            tr_case14_stub, tr_case15_stub,
        };
        static void (*const nr_work[6])(void) = {
            dpll_picker_case_worker, jit_case_worker, dith_case_worker, thd_case_worker,
            firchar_picker_case_worker, scrobble_case_worker,
        };
        for (int k = 0; k < 6; k++) {
            uint32_t fs = (uint32_t)(uintptr_t)nr_work[k];
            if (poke((uint32_t)(uintptr_t)nr_stub[k],
                     0x3c190000 | (fs >> 16)) ||
                poke((uint32_t)(uintptr_t)nr_stub[k] + 4,
                     0x37390000 | (fs & 0xffff))) {
                L("v13: row %d stub poke failed", 10 + k);
                return;
            }
            my_click_table[10 + k] = (uint32_t)(uintptr_t)nr_stub[k] - GP_APP;
        }
    }
    L("v11.6: click table @%p [0]=%08x [1]=%08x [8]=%08x [9]=%08x [10]=%08x [13]=%08x stub9=%p entry=%p",
      (void *)my_click_table, my_click_table[0], my_click_table[1],
      my_click_table[8], my_click_table[9], my_click_table[10], my_click_table[13],
      (void *)(uintptr_t)tr_case9_stub, (void *)(uintptr_t)iir_case_entry);
    /* the trampoline's four immediates (absolute relocs are not PIC-legal,
     * so the asm ships zeros; jr $t9 crosses segments safely) */
    uint32_t fe = (uint32_t)(uintptr_t)iir_case_entry;
    uint32_t fw = (uint32_t)(uintptr_t)iir_case_worker;
    if (poke(fe,     0x3c190000 | (fw >> 16)) ||
        poke(fe + 4, 0x37390000 | (fw & 0xffff)) ||
        poke(fe + 16, 0x3c190000 | (TR_EXIT_STUB >> 16)) ||
        poke(fe + 20, 0x37390000 | (TR_EXIT_STUB & 0xffff))) {
        L("v11: trampoline poke failed");
        return;
    }
    if (verify(row_patches, N(row_patches), "row patches")) return;
    if (apply(row_patches, N(row_patches))) return;
    L("v11: IIR row applied (adapter poke + count/label/click hooks, case @%#x)",
      (uint32_t)(uintptr_t)iir_case_entry);
    L("v13: settings v1 rows applied (build 206: 16-row list - IIR cycle, DPLL picker, 3x reg-13 cycle, FIR char picker, scrobbler toggle)");
}

static void anim_init(void)
{
    uint32_t f = (uint32_t)(uintptr_t)hd_step;
    FILE *ff = fopen(MODDIR "/fps", "r");
    if (ff) {
        int v;
        if (fscanf(ff, "%d", &v) == 1 && v >= 10 && v <= HD_N && HD_N % v == 0) hd_fps = v;
        else L("anim: " MODDIR "/fps must be 10, 12, 15, 20, 30 or 60 - using %d", hd_fps);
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
#if !DPSMOD_FINAL
    if (access(MODDIR "/nodebug", F_OK) != 0) {
        /* v11.4: append-mode, never truncate - a later boot's shutdown mirror
         * to the card must not eat the previous session's diagnostics (that
         * is how the v11.3 test session was lost).  The S92 version reset
         * cleans the file at each flash, so it stays bounded. */
        dlog = fopen(MODDIR "/dpsmod.log", "a");
        if (dlog) { fprintf(dlog, "=== boot ===\n"); fflush(dlog); }
    }
#endif
    /* /data/.dpsmod/mode: bit0 = code patches (+ boot re-apply), bit1 = label hooks,
     * bit2 = HD reel animation (default 7) */
    int mode = 7;
    FILE *mf = fopen(MODDIR "/mode", "r");
    if (mf) { if (fscanf(mf, "%d", &mode) != 1) mode = 7; fclose(mf); }
    L("dpsmod v%d (V1.3 player): init in %s, mode %d", VER, exe, mode);
    km_init();                          /* button remapping: independent of the mode bits */
    if (!(mode & 7)) { L("dpsmod: mode 0 - loaded, nothing patched"); return; }

    if (mode & 4) anim_init();          /* independent of the filter patches */
    if (mode & 1) row_init();           /* dps-l2-rea v10: the IIR row */

    if (mode & 1) fir_kmem_gate_load(); /* VER 54: the persisted kernel-table gate (a previous
                                          * process may have latched it and died - the file is
                                          * the only state that survives the restart) */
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
    /* dps-l2-rea v11.13: the ENTER routing ends at the screen's widget
     * registration record {0x38, 0x127cc, 0x4a6600, 0x704} at 0x701310 -
     * INSIDE THE READ-ONLY RX SEGMENT (the exec LOAD runs 0x400000..
     * 0x70F810; the RW LOAD starts at 0x71F810 - v11.12 wrote to the
     * unmapped gap between them and crash-looped at init).  Swap the
     * record's function word (0x701318) via the standard poke() so the
     * screen build registers OUR wrapper as the handler: sel==9 -> the
     * IIR toggle worker; everything else -> the stock interceptor. */
    {
        if (*(uint32_t *)0x701318 == 0x4a6600) {
            if (poke(0x701318, (uint32_t)(uintptr_t)row9_enter_wrap)) {
                L("v11.13: widget record poke failed @0x701318");
            } else {
                L("v11.13: widget record 0x701318 -> our wrapper");
            }
        } else {
            L("v11.13: record 0x701318 holds %#x (expected 0x4a6600) - skipped",
              *(uint32_t *)0x701318);
        }
    }
}
