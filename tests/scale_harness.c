/* scale_harness — QEMU-mipsel dynamic validation of the settings-v1.1
 * scale-dialog code (the crash-on-open fix; report §29.6) and of the
 * play-settings list identity contract (the wrap-loses-rows fix,
 * report §29.7).
 *
 * Compiles the REAL mod source (libdpsmod_trace.c, DPSMOD_FINAL) into the
 * binary and runs scale_open / scale_key / scale_close against a FAKE
 * litegui framework mmap'd at the real hiby_player addresses (the lg_*
 * functions and the object model as decoded from the V1.3 player: slots
 * hold direct function pointers; the +0x5c open method calls the build
 * callback through dlg+0x7c exactly as 0x478e20 does at 0x478f58:
 * lw t9, 0x7c(s0); jalr t9).
 *
 * Nix integration (modules/tests.nix):
 *   nix flake check                       -> runs this under qemu-mipsel
 *   nix build .#checks.x86_64-linux.scale-harness   (the same, directly)
 *   nix run .#scale-harness               -> build + run, log to stdout
 *
 * Manual build outside nix (the fwbuild shell's zig is the same
 * toolchain that builds libdpsmod.so byte-identically):
 *   zig cc -target mipsel-linux-musleabihf -mcpu=mips32r2 -Os -static \
 *        -Wl,--image-base=0x12000000 -I dps-l2/mod/libdpsmod \
 *        tests/scale_harness.c -ldl -o /tmp/scale-harness
 *   nix shell nixpkgs#qemu --command qemu-mipsel /tmp/scale-harness
 * Exit 0 + "ALL CHECKS PASSED" = good. The binary is placed at
 * 0x12000000 so the whole 0x400000..0x7a0000 player image area stays free
 * for the fake framework.
 *
 * Emulation limits (the flash remains the ground truth): no real
 * rendering, no PNG decode, no framework behavior beyond the decoded
 * contract. The vfork-based sh() spawn is shimmed to a logger —
 * clone(CLONE_VM|CLONE_VFORK) cannot run under qemu-user.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <spawn.h>

/* ---------------- assertions / log ---------------- */
static int fails;
#define CHECK(cond, ...) do { \
    if (!(cond)) { fails++; printf("FAIL: " __VA_ARGS__); printf("  (%s:%d)\n", __FILE__, __LINE__); } \
} while (0)
#define LOG(...) do { printf("  > " __VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

static void list_scenario(void);      /* the play-settings list (§29.7) */
static void rows_206_scenario(void);  /* build 206: the FIR char + scrobbler rows (§29.8) */

/* build 206: point the mod's state dir at a scratch directory so the
 * firchar/scrobble workers can be exercised (the device path /data/.dpsmod
 * does not exist on the host; libdpsmod_trace.c honors a pre-defined MODDIR) */
#define MODDIR "/tmp/dps-harness-mod"

/* shim: the vfork-based spawn is device-proven but cannot run under
 * qemu-user (clone(CLONE_VM|CLONE_VFORK)); log the command instead.
 * Include <sys/wait.h>/<spawn.h> first so the headers' own prototypes
 * are parsed before these call-site macros exist. */
static int fake_posix_spawn(pid_t *restrict pid, const char *restrict path,
                            const void *fa, const void *attr,
                            char *const argv[restrict], char *const envp[restrict])
{
    (void)path; (void)fa; (void)attr; (void)envp;
    LOG("sh: %s %s \"%s\"", argv[0], argv[1], argv[2] ? argv[2] : "");
    *pid = 1;
    return 0;
}
#define posix_spawn(p, pa, fa, at, av, ev) fake_posix_spawn((p), (pa), (fa), (at), (av), (ev))
#define waitpid(p, s, o)                   ((void)(p), *(s) = 0, (void)(o), 0)
#define posix_spawnattr_init(a)            ((void)(a), 0)
#define posix_spawnattr_setflags(a, f)     ((void)(a), 0)
#define posix_spawnattr_destroy(a)         ((void)(a), 0)

/* the real mod source (single TU; DPSMOD_FINAL compiles the logging out) */
#include "libdpsmod_trace.c"


/* ---------------- fake framework region ----------------
 * hiby_player is non-PIE at 0x400000; we map the whole low image area
 * RWX and drop hand-assembled trampolines at the exact addresses the
 * mod's constants reference. */
#define REGION_BASE 0x400000u
#define REGION_SIZE 0x3a0000u            /* up to 0x7a0000 */

/* trampoline: lui t9,hi; addiu t9,t9,lo; jr t9; nop */
static void put_trampoline(uint32_t at, void *fn)
{
    uint32_t t = (uint32_t)(uintptr_t)fn, hi = t >> 16, lo = t & 0xffff;
    if (lo & 0x8000) hi++;
    volatile uint32_t *p = (volatile uint32_t *)(uintptr_t)at;
    p[0] = 0x3c190000u | hi;
    p[1] = 0x27390000u | lo;
    p[2] = 0x03200008u;
    p[3] = 0;
}

/* exec area for the per-slot stub trampolines (0x481000.., unused by player) */
#define T_DLG_OPEN    0x481000u
#define T_DLG_CLOSE   0x481010u
#define T_SET_KEYL    0x481020u
#define T_SET_RINGL   0x481030u
#define T_IV_SETIMG   0x481040u
#define T_TV_TEXT     0x481050u
#define T_TV_78       0x481060u
#define T_TV_80       0x481070u
#define T_TV_7C       0x481080u

static void *fake_obj(size_t sz) { void *p = calloc(1, sz ? sz : 0x100); CHECK(p, "oom"); return p; }

static void *fake_act;          /* the fake activity picker_cur_activity resolves */

static void install_slot_stub(uint32_t slot_addr, uint32_t tramp)
{
    *(volatile uint32_t *)(uintptr_t)slot_addr = tramp;
}

/* ---------------- the lg_* stubs (at the real addresses) ---------------- */

static void *stub_lg_create_object(int cls, const void *name)
{
    const char *n = (const char *)name;
    LOG("lg_create_object(cls=%d, \"%s\")", cls, n);
    if (!strcmp(n, "lg_dialog_msg")) {
        void *dlg = fake_obj(0);
        uint32_t *d = (uint32_t *)dlg;
        d[0x40 / 4] = T_DLG_CLOSE;
        d[0x5c / 4] = T_DLG_OPEN;
        d[0x74 / 4] = T_SET_KEYL;
        d[0x78 / 4] = T_SET_RINGL;
        return dlg;
    }
    void *v = fake_obj(0);
    uint32_t *d = (uint32_t *)v;
    if (!strcmp(n, "lg_imageview")) {
        d[0x64 / 4] = T_IV_SETIMG;
    } else if (!strcmp(n, "lg_textview")) {
        d[0x74 / 4] = T_TV_TEXT;
        d[0x78 / 4] = T_TV_78;
        d[0x7c / 4] = T_TV_7C;
        d[0x80 / 4] = T_TV_80;
    }
    return v;
}

static void *cur_dlg;           /* the dialog currently being opened */
static int build_cb_was_called;

/* mimics 0x478e20 (the +0x5c method): lg_dialog_init + frame + build call */
static int stub_dlg_open(void *dlg, void *act, int x, int y, int w, int h)
{
    LOG("dlg_open(dlg=%p act=%p geom=(%d,%d,0x%x,0x%x))", dlg, act, x, y, w, h);
    CHECK(act == fake_act, "dlg_open: wrong activity");
    CHECK(x == 0 && y == 0xd2 && w == 0x140 && h == 0xf0, "dlg_open: geometry mismatch");
    cur_dlg = dlg;
    /* lg_dialog_init: creates the content viewgroup at dlg+0x28,
     * sets it as the view's data, registers in the dialog list */
    void *content = fake_obj(0);
    *(void **)((char *)dlg + 0x28) = content;
    *(void **)((char *)content + 0x20) = dlg;       /* lg_view_set_data */
    /* the stock open calls the build callback INSIDE (0x478f58:
     * lw t9, 0x7c(s0); jalr t9) - replicate it */
    int (**build)(void *) = (int (**)(void *))((char *)dlg + 0x7c);
    LOG("dlg_open: -> build callback %p (via dlg+0x7c)", (void *)(uintptr_t)*build);
    build_cb_was_called++;
    int rc = (*build)(dlg);
    LOG("dlg_open: build returned %d", rc);
    return 0;
}

/* mimics the framework teardown: flag, destroy, call the close callback */
static void stub_dlg_close(void *dlg)
{
    LOG("default close (dlg+0x40) on %p", dlg);
    int (**close)(void *, int, int, int) = (int (**)(void *, int, int, int))((char *)dlg + 0x80);
    LOG("teardown: -> close callback %p (via dlg+0x80)", (void *)(uintptr_t)*close);
    (*close)(dlg, 0, 0, 0);
}

static uint32_t recorded_keyl, recorded_ringl;

static int stub_set_key_listen(void *dlg, uint32_t fn)
{
    recorded_keyl = fn;
    LOG("set_key_listen(dlg=%p, fn=%#x)", dlg, fn);
    return 0;
}
static int stub_set_ring_listen(void *dlg, uint32_t fn)
{
    recorded_ringl = fn;
    LOG("set_ring_listen(dlg=%p, fn=%#x)", dlg, fn);
    return 0;
}

static void *stub_lg_image_load(const char *path, int cmode)
{
    LOG("lg_image_load(\"%s\", %d) -> fake bitmap", path, cmode);
    CHECK(cmode == 0, "image_load: expected cmode 0");
    return fake_obj(0);
}
static void stub_lg_image_unload(void *bmp) { LOG("lg_image_unload(%p)", bmp); }

static void stub_set_bg(void *view, void *bmp) { LOG("set_background(view=%p, bmp=%p)", view, bmp); }
static int  stub_add_view(void *vg, void *v)   { LOG("add_view(vg=%p, view=%p)", vg, v); return 0; }
static void stub_set_visible(void *v, int on)   { LOG("set_visible(%p, %d)", v, on); }
static void stub_redraw(void *v)                { LOG("redraw(%p)", v); }
static void stub_range2(void *v, int x, int y, int w, int h) { LOG("range2(%p, %d, %d, %d, %d)", v, x, y, w, h); }
static int  stub_set_timeout(void *dlg, int ms) { LOG("set_timeout(%p, %d)", dlg, ms); return 0; }
static int  stub_ring_pred(void *view, void *ev){ LOG("ring_pred(view=%p, ev=%p) [unexpected?]", view, ev); return 0; }
static void *stub_get_child(void *vg, int idx)  { LOG("get_child(%p, %d)", vg, idx); return fake_obj(0); }

static void stub_iv_set_img(void *v, uint32_t bmp) { LOG("imageview.set_image(%p, bmp=%#x)", v, bmp); }
static void stub_tv_set_text(void *v, uint32_t t)  { LOG("textview.set_text(%p, \"%s\")", v, (char *)(uintptr_t)t); }
static void stub_tv_78(void *v, int a, int b)       { LOG("textview.+0x78(%p, %d, %d)", v, a, b); }
static void stub_tv_80(void *v, int id)            { LOG("textview.+0x80(%p, id=%#x)", v, id); }
static void stub_tv_7c(void *v, int on)            { LOG("textview.+0x7c(%p, %d)", v, on); }

static int stub_data_set(int key, int val)         { LOG("lg_system_data_set(%d, %d)", key, val); return 0; }

/* ---------------- event helper ---------------- */
struct ev { int pad; int phase; int code; };
static void press(int phase, int code)
{
    struct ev e = { 0, phase, code };
    void *content = *(void **)((char *)cur_dlg + 0x28);
    int r = scale_key(content, &e);
    LOG("scale_key(phase=%d code=%d) -> %d", phase, code, r);
}

int main(void)
{
    /* 1. map the fake player image area */
    void *m = mmap((void *)(uintptr_t)REGION_BASE, REGION_SIZE,
                   PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(m == (void *)(uintptr_t)REGION_BASE, "mmap failed");

    /* build 206: the scratch state dir for the row workers */
    mkdir(MODDIR, 0755);
    unlink(MODDIR "/firchar");
    unlink(MODDIR "/scrobble");
    unlink(MODDIR "/fir.sh");
    unlink(MODDIR "/iir");          /* the IIR scale walk above leaves its state:
                                       keep the fir.sh check below deterministic */
    unlink(MODDIR "/dpll");

    /* 2. the class-name strings at their real addresses */
    strcpy((char *)(uintptr_t)0x680664, "lg_textview");
    strcpy((char *)(uintptr_t)0x680680, "lg_imageview");
    strcpy((char *)(uintptr_t)0x680c6c, "lg_dialog_msg");

    /* 3. the picker_cur_activity chain:
     * *(0x76a214) = b in [0x71f810, 0x797b70]; *(b-0x4d0) = instance;
     * instance+0x50 must hold a value in [0x680000, 0x6a0000) */
    fake_act = fake_obj(0);
    *(void **)((char *)fake_act + 0x50) = (void *)(uintptr_t)0x680c6c;
    *(uint32_t *)(uintptr_t)0x76a214 = 0x720000;
    *(void **)(uintptr_t)(0x720000 - 0x4d0) = fake_act;

    /* 4. the lg_* trampolines at the mod's constant addresses */
    put_trampoline(0x45b240, stub_lg_create_object);
    put_trampoline(0x4209c0, stub_data_set);      /* lg_system_data_set (filt_apply) */
    put_trampoline(0x45e5e0, stub_lg_image_load);
    put_trampoline(0x45e660, stub_lg_image_unload);
    put_trampoline(0x476320, stub_set_bg);
    put_trampoline(0x476c20, stub_add_view);
    put_trampoline(0x476680, stub_set_visible);
    put_trampoline(0x4762c0, stub_redraw);
    put_trampoline(0x4764c0, stub_range2);
    put_trampoline(0x477580, stub_set_timeout);
    put_trampoline(0x472120, stub_ring_pred);
    put_trampoline(0x4769a0, stub_get_child);
    /* the object-slot stubs */
    put_trampoline(T_DLG_OPEN,  stub_dlg_open);
    put_trampoline(T_DLG_CLOSE, stub_dlg_close);
    put_trampoline(T_SET_KEYL,  stub_set_key_listen);
    put_trampoline(T_SET_RINGL, stub_set_ring_listen);
    put_trampoline(T_IV_SETIMG, stub_iv_set_img);
    put_trampoline(T_TV_TEXT,  stub_tv_set_text);
    put_trampoline(T_TV_78,    stub_tv_78);
    put_trampoline(T_TV_80,    stub_tv_80);
    put_trampoline(T_TV_7C,    stub_tv_7c);

    printf("== scale_open(9) IIR ==\n");
    CHECK(scale_open(9) == 1, "scale_open(9) must report opened");
    CHECK(scale_active == 1, "scale_active after open");
    CHECK(build_cb_was_called == 1, "the open must run the build callback exactly once");
    CHECK(recorded_keyl != 0, "key listener installed");
    CHECK(recorded_ringl == 0x472120, "ring listener must be LG_RING_PRED");
    void *dlg9 = sc.dlg;

    printf("== moves within range (IIR 0->1->2->3) ==\n");
    press(2, 8); CHECK(sc.cur == 1, "cur==1 after NEXT");
    press(2, 8); CHECK(sc.cur == 2, "cur==2 after NEXT");
    press(2, 8); CHECK(sc.cur == 3, "cur==3 after NEXT");
    printf("== clamp at top ==\n");
    press(2, 8); CHECK(sc.cur == 3, "cur must clamp at 3");
    printf("== clamp at bottom ==\n");
    press(2, 4); press(2, 4); press(2, 4); press(2, 4); CHECK(sc.cur == 0, "cur must clamp at 0");
    printf("== repeat phases also move ==\n");
    press(3, 8); CHECK(sc.cur == 1, "cur==1 after phase-3 NEXT");

    printf("== the opening-release guard then close ==\n");
    usleep(500 * 1000);                 /* past the 400 ms swallow window */
    press(2, 16);                       /* ENTER release -> default close -> close cb */
    CHECK(scale_active == 0, "scale_active cleared by close");
    CHECK(sc.dlg == 0, "sc.dlg cleared");
    (void)dlg9;

    printf("== scale_open(10) DPLL ==\n");
    build_cb_was_called = 0;
    CHECK(scale_open(10) == 1, "scale_open(10) must report opened");
    CHECK(sc.n == 5, "DPLL scale has 5 steps");
    CHECK(build_cb_was_called == 1, "build ran once");
    printf("== walk the whole DPLL scale incl. Off ==\n");
    press(2, 4); press(2, 4); press(2, 4); press(2, 4);
    CHECK(sc.cur == 0 || sc.cur == 4, "walked to an end");
    for (int i = 0; i < 6; i++) press(2, 8);   /* full sweep to the other end */
    printf("== close and reopen debounce ==\n");
    usleep(500 * 1000);
    press(2, 16);
    CHECK(scale_active == 0, "closed");

    printf("== parallel-path open debounce ==\n");
    CHECK(scale_open(9) == 1, "first open goes through");
    CHECK(scale_open(10) == 1, "second open while active must be swallowed, not fail");

    list_scenario();
    rows_206_scenario();

    printf(fails ? "== %d CHECK(S) FAILED ==\n" : "== ALL CHECKS PASSED ==\n", fails);
    return fails ? 1 : 0;
}

/* ---------------- fake play-settings list framework (report §29.7) ----------------
 *
 * The decoded stock contract this scenario replicates:
 *  - the play-settings screen is built by on_create (FUN_004a7020): a fresh
 *    LV + a fresh adapter (lg_list_create(9, 0x208), entries from
 *    play_set.ini).  Backing out EXITS the activity, so every re-entry
 *    re-runs on_create; the fresh adapter lands at the same heap address
 *    (the same allocation sequence over a freshly churned heap).
 *  - set_data_list (lv+0x94, 0x47d960): lv->0x68 = adapter, a RAW-slot
 *    count read, then refresh(lv, 0) with sel = 0.
 *  - the count consumers split in two classes (§29.7):
 *      A: refresh (0x47cfe0) / select (0x47d560) / movers (0x47e320,
 *         0x47d7c0) read  if (lv->0x7c < 0) adapter->m0x30() else lv->0x80.
 *         The REFRESH's read is the ONE site the mod patches
 *         (0x47d380 -> tr_count); the others call the slot as-is.
 *      B: set_data_list and the knob set_next/prev_select_index call the
 *         adapter slot raw, always.
 *  - the movers: target = (count + sel - step) % count for PREV, the
 *    3-entry exclusion table at lv->0xec/0xf0/0xf4 consulted per step,
 *    then select(lv, target, 1, dir).
 *  - the select's scroll math: with count 9 and PREV@0 wrapping to 8,
 *    first = 9 - 7 = 2 -> the window renders rows 2..8: the reported
 *    "last row is Channel Balance" geometry.
 *  - the refresh renders rows [first..count) until 7 fill the screen,
 *    calling the row-create hook per row (tr_create refills tr_row_vg).
 */
static char devheap[0x8000];
static size_t devheap_top;
static void *dev_alloc(size_t sz)
{
    size_t rounded = (sz + 15) & ~15UL;
    void *p = devheap + devheap_top;
    devheap_top += rounded;
    memset(p, 0, rounded);
    return p;
}

static const char16_t up_entry[]      = u"Up...";
static const char16_t balance_entry[] = u"Channel Balance";
static const char16_t filler_entry[]  = u"stock row";
static int stock_cnt(void *self, int arg) { (void)self; (void)arg; return 9; }
static int stock_lbl(void *self, int row)
{
    (void)self;
    if (row == 0) return (int)(intptr_t)up_entry;
    if (row == 8) return (int)(intptr_t)balance_entry;
    return (int)(intptr_t)filler_entry;
}
static int stock_getsel(void *self, int arg)
{ (void)arg; return *(int *)((char *)self + 0x74); }

static int fw_first, fw_last, fw_total;      /* the rendered window */
static void fw_refresh(void *lv, int first) /* 0x47cfe0 */
{
    int count = *(int *)((char *)lv + 0x7c) < 0
        ? tr_count(lv)                        /* the patched site's contract */
        : *(int *)((char *)lv + 0x80);
    fw_total = count;
    if (count <= 0 || first >= count) return;
    *(int *)((char *)lv + 0xc4) = first;
    *(int *)((char *)lv + 0xc8) = 0;
    fw_first = first;
    fw_last = first;
    for (int row = first; row < count; row++) {
        fw_last = row;
        (*(int *)((char *)lv + 0xc8))++;
        tr_create(row, lv);                   /* the row-create hook */
        if (*(int *)((char *)lv + 0xc8) >= 7) break;   /* the 7-row screen */
    }
}

static void fw_select(void *lv, int row, int a3, int a4)   /* 0x47d560 */
{
    (void)a3;
    if (!lv || *(int *)((char *)lv + 0x74) == row) return;
    void *adapter = *(void **)((char *)lv + 0x68);
    int count = *(int *)((char *)lv + 0x7c) < 0
        ? (int)(intptr_t)((*(tr_vmethod_t *)((char *)adapter + 0x30))(adapter, 0))
        : *(int *)((char *)lv + 0x80);
    int first = *(int *)((char *)lv + 0xcc);
    int visible = *(int *)((char *)lv + 0xc8);
    int step = *(int *)((char *)lv + 0xe4);
    int nf = first;
    /* the outside test includes row == first+visible (exactly one past the
     * bottom): the stock select rescrolls there too (0x47d560's
     * `param_2 == iVar3 -> LAB_4d5c0` branch) - invisible with 14 rows,
     * it decides whether selecting the LAST row of a 16-row list scrolls */
    if (row < first || first + visible <= row) {
        if (count < visible) nf = 0;
        else {
            nf = count - visible;             /* the anchor path keeps this */
            if (count >= row + visible) {     /* not clamped to the bottom */
                if (a4 == 1 && step > 1) { nf = row - visible + 1; if (nf < 0) nf = 0; }
                else nf = row;
            }
        }
    }
    *(int *)((char *)lv + 0x70) = *(int *)((char *)lv + 0x74);
    *(int *)((char *)lv + 0x74) = row;
    *(int *)((char *)lv + 0xcc) = nf;
    fw_refresh(lv, nf);
}

static void fw_prev_key(void *lv)            /* 0x47e320 */
{
    if (!lv) return;
    void *adapter = *(void **)((char *)lv + 0x68);
    if (!adapter) return;
    int count = *(int *)((char *)lv + 0x7c) < 0
        ? (int)(intptr_t)((*(tr_vmethod_t *)((char *)adapter + 0x30))(adapter, 0))
        : *(int *)((char *)lv + 0x80);
    int sel = *(int *)((char *)lv + 0x74);
    if (count <= 0 || sel == -1) return;
    int step = *(int *)((char *)lv + 0xe4);
    int target = ((count + sel - step) % count);
    for (int i = 0; i < 3; i++) {            /* the exclusion table */
        int skip = *(int *)((char *)lv + 0xec + 4 * i);
        if (skip != -1 && skip == target) target = ((target + count - step) % count);
    }
    fw_select(lv, target, 1, 0);
}

static void fw_next_key(void *lv)            /* 0x47d7c0 */
{
    if (!lv) return;
    void *adapter = *(void **)((char *)lv + 0x68);
    if (!adapter) return;
    int count = *(int *)((char *)lv + 0x7c) < 0
        ? (int)(intptr_t)((*(tr_vmethod_t *)((char *)adapter + 0x30))(adapter, 0))
        : *(int *)((char *)lv + 0x80);
    int sel = *(int *)((char *)lv + 0x74);
    if (count <= 0 || sel == -1) return;
    int step = *(int *)((char *)lv + 0xe4);
    int target = (sel + step) % count;
    for (int i = 0; i < 3; i++) {
        int skip = *(int *)((char *)lv + 0xec + 4 * i);
        if (skip != -1 && skip == target) target = (target + step) % count;
    }
    fw_select(lv, target, 1, 1);
}

static void fw_set_data_list(void *lv, void *adapter)   /* 0x47d960 (lv+0x94) */
{
    if (!lv || !adapter) return;
    *(void **)((char *)lv + 0x68) = adapter;
    int count = (int)(intptr_t)((*(tr_vmethod_t *)((char *)adapter + 0x30))(adapter, 0));
    if (count > 0) {
        *(int *)((char *)lv + 0x74) = 0;
        fw_refresh(lv, 0);
    }
}

static void *fw_build_screen(void)           /* on_create (FUN_004a7020) */
{
    char *lv = dev_alloc(0x108);             /* the class size */
    char *adapter = dev_alloc(0x40);          /* lg_list_create(9, 0x208) */
    *(tr_vmethod_t *)(adapter + 0x2c) = (tr_vmethod_t)(void *)stock_lbl;
    *(tr_vmethod_t *)(adapter + 0x30) = (tr_vmethod_t)(void *)stock_cnt;
    *(int *)(lv + 0x74) = -1;                /* the constructor's s1 = -1 */
    *(int *)(lv + 0x7c) = -1;
    *(int *)(lv + 0x80) = 0;
    *(int *)(lv + 0xc4) = -1;
    *(int *)(lv + 0xc8) = 0;
    *(int *)(lv + 0xe4) = 1;
    *(int *)(lv + 0xec) = -1; *(int *)(lv + 0xf0) = -1; *(int *)(lv + 0xf4) = -1;
    *(tr_vmethod_t *)(lv + 0xa0) = (tr_vmethod_t)(void *)stock_getsel;
    fw_set_data_list(lv, adapter);
    return lv;
}

static void list_scenario(void)
{
    printf("== the play-settings list: first build (fresh screen) ==\n");
    char *lv1 = fw_build_screen();
    char *adapter1 = *(char **)(lv1 + 0x68);
    CHECK(tr_poked_adapter == (void *)adapter1, "the adapter was identified");
    CHECK(*(tr_vmethod_t *)(adapter1 + 0x30) == (tr_vmethod_t)tr_wrap_cnt,
          "adapter +0x30 poked to tr_wrap_cnt");
    CHECK(fw_total == 16 && fw_first == 0 && fw_last == 6, "16 rows (build 206), window 0..6");
    CHECK(tr_row_vg[6] != 0 && tr_row_vg[15] == 0, "only the visible rows were created");

    printf("== navigation reaches the custom rows ==\n");
    for (int i = 0; i < 9; i++) fw_next_key(lv1);
    CHECK(*(int *)(lv1 + 0x74) == 9, "9x NEXT reaches row 9 (the first custom row)");
    CHECK(*(int *)(lv1 + 0xcc) == 7, "window scrolled (rows 7..13: row 7 rescrolled, 8/9 inside)");
    CHECK(tr_row_vg[9] != 0, "row 9's view was created");
    fw_next_key(lv1); fw_next_key(lv1); fw_next_key(lv1); fw_next_key(lv1);
    CHECK(*(int *)(lv1 + 0x74) == 13, "row 13 reachable");
    CHECK(*(int *)(lv1 + 0xcc) == 7, "rows 9..13 stay inside the 7..13 window");
    fw_next_key(lv1); fw_next_key(lv1);
    CHECK(*(int *)(lv1 + 0x74) == 15, "rows 14/15 reachable (FIR char + scrobbler)");
    CHECK(*(int *)(lv1 + 0xcc) == 9, "selecting row 14 scrolls to rows 9..15");
    CHECK(tr_row_vg[15] != 0, "row 15's view was created");
    fw_next_key(lv1);
    CHECK(*(int *)(lv1 + 0x74) == 0, "NEXT wraps 15 -> 0");

    printf("== activity destroy + rebuild: on_create re-runs at the same addresses ==\n");
    devheap_top = 0;                       /* the activity exit frees the screen */
    char *lv2 = fw_build_screen();
    CHECK(*(char **)(lv2 + 0x68) == adapter1,
          "the rebuilt adapter lands at the same heap address (the reported trigger)");
    CHECK(*(int *)(lv2 + 0x74) == 0, "fresh build selects row 0");

    printf("== PREV on row 0 (the reported trigger) ==\n");
    fw_prev_key(lv2);
    CHECK(*(int *)(lv2 + 0x74) == 15, "the wrap must reach row 15, not row 8");
    CHECK(*(int *)(lv2 + 0xcc) == 9, "the window must scroll to rows 9..15");
    CHECK(fw_last == 15, "row 15 rendered (window 9..15)");
    CHECK(*(tr_vmethod_t *)(lv2 + 0x8c) == (tr_vmethod_t)lv_passthru,
          "the ENTER pass-through reinstalled on the rebuilt LV");

    printf("== the NEXT rebuild still reaches the custom rows (stickiness) ==\n");
    devheap_top = 0;
    char *lv3 = fw_build_screen();
    fw_prev_key(lv3);
    CHECK(*(int *)(lv3 + 0x74) == 15, "the next rebuild wraps to 15 too");
    CHECK(*(int *)(lv3 + 0xcc) == 9 && fw_last == 15, "window 9..15 after rebuild 3");
}

/* ---------------- build 206 (report §29.8): rows 14/15 ----------------
 * The FIR character picker (picker instance #3) and the scrobbler toggle,
 * end to end against the same fake framework: the picker swap (count/label
 * through the adapter slots), the opening-release swallow, a real pick via
 * the tail (fir_apply: state file + the upload helper script + the mute
 * discipline content), the close (slots restored), the Digital-Filter
 * cross-row coherence (a shape pick resets firchar to Standard), and the
 * scrobbler toggle's file/label round-trip. */
static int file_contains(const char *path, const char *needle)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    static char buf[65536];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    return !!strstr(buf, needle);
}
static int count_str(const char *path, const char *needle)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    static char buf[65536];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    int c = 0;
    const char *p = buf;
    while ((p = strstr(p, needle))) { c++; p += strlen(needle); }
    return c;
}

static void rows_206_scenario(void)
{
    printf("== build 206: the row labels read live state ==\n");
    CHECK(row_label(14) == firchar_row_lbl[0], "row 14: Filter Character: Standard (absent file)");
    CHECK(row_label(15) == scrobble_lbl[0], "row 15: Scrobbler: Off (absent file)");

    printf("== the FIR character picker (row 14) ==\n");
    firchar_picker_case_worker();
    CHECK(picker_active == 1, "the picker opened");
    CHECK(pk == &fir_inst, "the FIR instance owns the screen");
    CHECK(picker_count(NULL, 0) == 7, "7 entries (safe six + Standard)");
    CHECK(picker_label(NULL, 0) == firchar_entry_lbl(0), "entry 0 = Standard");
    CHECK(!memcmp(picker_label(NULL, 1), u"NOS Pulse", sizeof u"NOS Pulse"), "entry 1 = NOS Pulse");
    CHECK(*(tr_vmethod_t *)((char *)tr_poked_adapter + 0x30) == (tr_vmethod_t)picker_count,
          "adapter +0x30 swapped to picker_count");

    /* navigate to entry 2 (NOS Mild) through the fake framework's movers.
     * The fake LV has no +0x9c select method, so picker_open's highlight
     * call is a no-op - set the selection to entry 0 first, as the real
     * picker_open does via m9c. */
    *(int *)((char *)tr_lv + 0x74) = 0;
    fw_next_key(tr_lv); fw_next_key(tr_lv);
    CHECK(*(int *)((char *)tr_lv + 0x74) == 2, "NEXT x2 selects entry 2");

    /* the opening ENTER-release is swallowed; the next one picks */
    struct ev e = { 0, 2, 16 };
    CHECK(picker_tail(tr_lv, (int)(intptr_t)&e) == 1 && picker_active == 1,
          "the opening ENTER-release swallowed");
    CHECK(picker_tail(tr_lv, (int)(intptr_t)&e) == 1, "the real pick handled");
    CHECK(picker_active == 0, "the picker closed after the pick");
    CHECK(*(tr_vmethod_t *)((char *)tr_poked_adapter + 0x30) == (tr_vmethod_t)tr_wrap_cnt,
          "adapter slots restored to the settings list");
    CHECK(firchar_state() == 2, "the firchar state file holds 2 (NOS Mild)");
    CHECK(row_label(14) == firchar_row_lbl[2], "row 14's title now NOS Mild");

    printf("== the upload helper script (the vendor sequence + the mute discipline) ==\n");
    CHECK(count_str(MODDIR "/fir.sh", "echo \"37 0x02\" > $T") == 144,
          "144 prog_we pulses (128 stage-1 + 16 stage-2 words)");
    CHECK(count_str(MODDIR "/fir.sh", "echo \"37 0x04\" > $T") == 2,
          "both stage loops end with the 0x04 ending");
    CHECK(count_str(MODDIR "/fir.sh", "echo \"37 0x05\" > $T") == 1, "one engage (0x05)");
    CHECK(file_contains(MODDIR "/fir.sh", "echo \"16 0xFF\" > $T") &&
          file_contains(MODDIR "/fir.sh", "echo \"17 0xFF\" > $T"), "both channel volumes muted raw");
    {
        char exp[128];
        snprintf(exp, sizeof exp, "amixer -q cset " MIXER " %d", 9 + iir_state());
        CHECK(file_contains(MODDIR "/fir.sh", exp),
              "the IIR-cave volume restore baked in (iir = %d)", iir_state());
    }
    CHECK(file_contains(MODDIR "/fir.sh", "echo \"32 0x7F\" > $T"), "stage-1 idx 0x7F (word 127) present");
    CHECK(file_contains(MODDIR "/fir.sh", "echo \"32 0x8C\" > $T"), "stage-2 idx 0x8C (0x80|12, the 0x77CA8D00 slot) present");

    printf("== cross-row coherence: a Digital Filter pick resets firchar ==\n");
    filt_apply(0);                          /* pick Fast Min-Phase in the filter picker */
    CHECK(firchar_state() == 0, "firchar back to Standard after a shape pick");
    CHECK(row_label(14) == firchar_row_lbl[0], "row 14's title back to Standard");
    firchar_write(3);
    filt_apply(8);                         /* even the picker's own NOS route resets it */
    CHECK(firchar_state() == 0, "firchar reset by the stock-NOS pick too");
    firchar_write(0);                      /* leave the state clean for the next run */

    printf("== the scrobbler toggle (row 15) ==\n");
    scrobble_case_worker();
    CHECK(flag_state(MODDIR "/scrobble", 0) == 1, "one tap: the state file = 1");
    CHECK(row_label(15) == scrobble_lbl[1], "row 15's title: Scrobbler: On");
    usleep(400 * 1000);                    /* past the 300 ms debounce */
    scrobble_case_worker();
    CHECK(flag_state(MODDIR "/scrobble", 0) == 0, "second tap: the state file = 0");
    CHECK(row_label(15) == scrobble_lbl[0], "row 15's title: Scrobbler: Off");
}
