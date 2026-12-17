/* scale_harness — QEMU-mipsel dynamic validation of the settings-v1.1
 * scale-dialog code (the crash-on-open fix; report §29.6).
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
#include <sys/wait.h>
#include <spawn.h>

/* ---------------- assertions / log ---------------- */
static int fails;
#define CHECK(cond, ...) do { \
    if (!(cond)) { fails++; printf("FAIL: " __VA_ARGS__); printf("  (%s:%d)\n", __FILE__, __LINE__); } \
} while (0)
#define LOG(...) do { printf("  > " __VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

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

    printf(fails ? "== %d CHECK(S) FAILED ==\n" : "== ALL CHECKS PASSED ==\n", fails);
    return fails ? 1 : 0;
}
