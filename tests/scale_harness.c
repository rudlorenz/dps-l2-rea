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
#include <stdarg.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/file.h>                /* flock - the keymap passivity seam scenario */
#include <spawn.h>

/* ---------------- assertions / log ---------------- */
static int fails;
#define CHECK(cond, ...) do { \
    if (!(cond)) { fails++; printf("FAIL: " __VA_ARGS__); printf("  (%s:%d)\n", __FILE__, __LINE__); } \
} while (0)
#define LOG(...) do { printf("  > " __VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

static void list_scenario(void);      /* the play-settings list (§29.7) */
static void rows_206_scenario(void);  /* build 206: the FIR char + scrobbler rows (§29.8) */
static void fake_chip_scenario(void); /* build 206r2: the fake ES9038PRO + script interpreter (§29.9) */
static void reapply_scenario(void);   /* build 206r2: the boot-reapply state machine */
static void picker_edge_scenario(void);   /* build 206r2: picker edge cases */
static void failures_scenario(void);      /* build 206r2: graceful failure paths */
static void km_scenario(void);            /* build 206r2: the keymap RUNTIME path (§29.11) */
static void km_daemon_seam_scenario(void); /* 207 flip: the passivity seam (§9.4) */
static void ver52_fixes_scenario(void);     /* build 206r4 VER 52: the VER-52 fix set (report §29.13) */
static void ver53_fixes_scenario(void);     /* build 206r4 VER 53: the VER-53 fix set (report §29.13) */
static void ver54_fixes_scenario(void);     /* build 206r4 VER 54: the VER-54 fix set (report §29.13) */
static void ver56_fixes_scenario(void);     /* build 207 VER 56: the rails-down pick park (report §35.2) */
static void reconciler_legacy_scenario(void);  /* 207 Phase 1 step 3: the reconciler over the real legacy route */
static void reconciler_kernel_scenario(void);  /* 207 Phase 3 §5 step 4: the kernel FIR ABI route (the fake ABI model) */
static void kmem_recreate(void);         /* VER 52: (re)seed the kmem seam with the unity pulse */
static void fake_drain_testnode(void);   /* VER 52: used by the rows scenario (defined later) */
static void scrobble_cmd_scenario(void);  /* build 206r2: emitted commands + dispatch routing */
static void negative_scenario(void);      /* patch-anchor negative controls + label matrix */

/* build 206: point the mod's state dir at a scratch directory so the
 * firchar/scrobble workers can be exercised (the device path /data/.dpsmod
 * does not exist on the host; libdpsmod_trace.c honors a pre-defined MODDIR).
 * 206r2 test seams (report §29.9): TESTNODE redirects the es9038_test sysfs
 * node into the scratch dir and IRQFILE the reapply's /proc/interrupts watch
 * - both honored by #ifndef guards in the mod source. */
#define MODDIR "/tmp/dps-harness-mod"
#define TESTNODE MODDIR "/es9038_test"
#define IRQFILE  MODDIR "/irqs"
/* 206r4 (§29.13): the /dev/mem seam.  The mod's kernel-table route
 * lseek+writes its 128-word stage-1 image at physical offset 0x41d5a4 of
 * FIR_KMEM_PATH; the harness points that at a scratch file (lseek+write
 * behave identically), and fake_fir_init - the model of the kernel's NOS
 * cave - reads the same file at the same offset, so the whole
 * table-swap -> cave-upload chain runs END TO END and the file's
 * after-state (the unity pulse restored) is assertable. */
#define FIR_KMEM_PATH MODDIR "/kmem.bin"
/* 206r2 second session (report §29.11): KM_TEST activates the keymap
 * runtime seams in keymap.inc - the marker-file SD mount (the scrobbler's
 * SCROBBLED_TEST_SD_FILE pattern) and the pre-seeded gpio-keys fd bypass.
 * Production defines no KM_TEST: the preprocessed .so source is unchanged
 * (verified: md5 79c53ec3... through both seams). */
#define KM_TEST 1
#define KM_SD    MODDIR "/km_sd.txt"
#define KM_INT   MODDIR "/keymap.txt"

/* ---------------- the fake ES9038PRO + the decoded driver (§29.9) ---------
 * A register-level model of exactly what the disassembly decoded,
 * so the mod's generated scripts execute END TO END under the harness and
 * their end state can be asserted.  The contract the model enforces
 * (206r4, report §29.13 - the round-7 device probe + the COMPLETED setter
 * decode; the round-5 read had stopped after each setter's first two calls
 * and missed the post-epilogue pair):
 *   - es9038_test "R V" writes are RAW: they hit the chip and bypass the
 *     driver cache (only reg 7 passes through the merge cave, which folds
 *     just the iir bits [2:1] into the cache and always rewrites it);
 *   - the volume setters chip-write ALL EIGHT volume regs: ch1's
 *     0x8034b96c calls 0x8034b78c with 0x14/0x16/0x10/0x12 (regs 20, 22,
 *     16, 18) and ch2's 0x8034b8d8 mirrors with 21/23/17/19, each <- its
 *     cache slot - so every cave discipline (shape/NOS/IIR) mutes and
 *     restores all eight regs, device-probed in round 7 (reg 16 read
 *     0x16 -> 0xFF -> 0x16 across the cset window).  The round-5 stuck
 *     silence is corrected in place: the flashed 206 carried the §29.10
 *     scrambled emit - the garbage filter was the silence, and the
 *     stream-start filter re-assert cleared it, not volume registers;
 *   - the Digital Filter put dispatches values 9..12 into the IIR cave
 *     UNCONDITIONALLY (no same-value skip anywhere) and 0..7 through the
 *     stock shape path (value 5 = the stock skip); value 8 is the kernel's
 *     own NOS engage: all-eight mute, Audio_FIR_Init (stage-1 from the
 *     kernel table = the 206r4 kmem seam file, stage-2 = the vendor
 *     image), FIR_EN(1): reg 37 = 5 + the cache's shape bits cleared,
 *     restore;
 *   - while the rails are down every I2C NACKs (kernel-side cache updates
 *     still happen - the setters store before the write helper retries). */
static uint8_t chip[256];               /* the chip register file */
static uint8_t dcache[256];             /* the driver's cache[reg].val */
static uint32_t fake_ram[2][128];       /* stage-1 / stage-2 coefficient RAM as uploaded */
static int fake_rails;                  /* 0 = codec unpowered: all I2C NACKs */
static unsigned long long n_i2c_writes; /* chip writes that LANDED (rails up) */
static unsigned long long n_i2c_tries;  /* writes attempted (NACKs included) */
/* VER 53: the ring is 1 MB and drops the OLDEST
 * HALF when full - the 16 KB VER 52 model RESET the whole buffer on
 * overflow, which could land between the verify's two greps and make
 * post < pre (a false "not confirmed" the real kernel ring cannot
 * produce that easily: it drops old lines one at a time).  A full
 * personality script printks ~30 KB, and the failure-path scenarios run
 * several of them back-to-back, so 1 MB keeps every verify window
 * overflow-free. */
static char fake_dmesg[1024 * 1024];      /* the printk ring model */
static size_t fake_dmesg_len;
static char last_sh_cmd[512];           /* the last command the mod sh()ed */
static char fake_T[256];                /* the script's T= variable */
static int ld_stage, ld_idx;            /* the loader protocol's reg-32 address */
static uint8_t ld_bytes[4];             /* regs 33..36 */
static unsigned n_unknown_cmds;         /* interpreter robustness counter */

static void fake_printk(const char *fmt, ...)
{
    char line[256];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n + 1 > sizeof fake_dmesg) return;
    if (fake_dmesg_len + (size_t)n + 1 > sizeof fake_dmesg) {   /* VER 53: drop the OLDEST half - the */
        size_t keep = fake_dmesg_len / 2;                        /* old wholesale reset could land inside */
        memmove(fake_dmesg, fake_dmesg + keep, fake_dmesg_len - keep);  /* a verify's two-grep window */
        fake_dmesg_len -= keep;
    }
    memcpy(fake_dmesg + fake_dmesg_len, line, (size_t)n + 1);
    fake_dmesg_len += (size_t)n;
    fake_dmesg[fake_dmesg_len++] = '\n';
    fake_dmesg[fake_dmesg_len] = 0;
}

/* the driver's cache-write helper (es9038_pro_i2c_write @0x8034b78c):
 * reads cache[reg].val and I2C-writes it; the cache is the source of truth */
static void fake_write_cached(int reg)
{
    n_i2c_tries++;
    if (fake_rails) { chip[reg] = dcache[reg]; n_i2c_writes++; }
}

/* the volume setters (es9038pro_set_lrch_volume @0x8034b96c / 0x8034b8d8),
 * 206r4 decode complete: store the value into all four per-channel cache
 * slots, then chip-write ALL FOUR per-channel regs via 0x8034b78c(reg)
 * <- cache[reg].val - ch1 in the setter's own call order 0x14/0x16/0x10/0x12
 * (regs 20, 22, 16, 18), ch2 mirrored (21, 23, 17, 19).  The round-5 read
 * stopped after the first two calls; the device round-7 probe + this decode
 * settled the truncation. */
static void fake_set_ch1(int v)
{
    dcache[16] = dcache[18] = dcache[20] = dcache[22] = (uint8_t)v;
    fake_write_cached(20); fake_write_cached(22);
    fake_write_cached(16); fake_write_cached(18);
}
static void fake_set_ch2(int v)
{
    dcache[17] = dcache[19] = dcache[21] = dcache[23] = (uint8_t)v;
    fake_write_cached(21); fake_write_cached(23);
    fake_write_cached(17); fake_write_cached(19);
}

/* the kernel's own FIR upload (Audio_FIR_Init) + engage (FIR_EN(1)) - the
 * device-proven NOS route; modeled as: stage-1 RAM <- the KERNEL's table,
 * which since 206r4 is the kmem seam file at offset 0x41d5a4 (the .so's
 * fir_kmem_xfer writes our personality there before the cset and the
 * unity pulse back after; if the file is unreadable the model falls back to
 * the unity pulse - the hunk-9 state the real kernel table holds between
 * applies), stage-2 <- the vendor rodata image (fir_stage2, verbatim),
 * reg 37 = 5, the cache's shape bits cleared (the FIR-put body).
 * fake_unity_tbl points at fir_nos_pulse - it is set after the mod include
 * (the tables live below this line). */
static const unsigned int *fake_unity_tbl;   /* <- fir_nos_pulse, set after the mod include */
static const unsigned int fake_stage2_img[16] = {   /* the vendor stage-2 rodata, verbatim (== fir_stage2) */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x77CA8D00u, 0x77CA8D00u, 0, 0,
};
static void fake_fir_init(void)
{
    n_i2c_tries++;                     /* the loader writes are raw I2C: all NACK with the rails down */
    if (fake_rails) {
        n_i2c_writes++;
        FILE *f = fopen(FIR_KMEM_PATH, "rb");
        if (f && fseek(f, 0x41d5a4, SEEK_SET) == 0 &&
            fread(fake_ram[0], 4, 128, f) == 128) {
            fclose(f);   /* the harness runs LE like the target: the words land as-is */
        } else {
            if (f) fclose(f);
            for (int i = 0; i < 128; i++) fake_ram[0][i] = fake_unity_tbl ? fake_unity_tbl[i] : 0;
        }
        for (int i = 0; i < 16; i++) fake_ram[1][i] = fake_stage2_img[i];
        chip[37] = 0x05;
    }
    dcache[7] &= 0x1f;                  /* FIR_EN(1) clears the cache's shape bits (kernel memory) */
}

/* the raw es9038_test two-field write ("R 0xVV"): raw I2C - bypasses the
 * driver cache everywhere except the reg-7 merge cave */
static void fake_test_write(int reg, int val)
{
    val &= 0xFF;
    if (reg == 7) {                        /* the MERGE cave @0x803d5c74 */
        dcache[7] = (dcache[7] & 0xF9) | (val & 0x06);
        fake_write_cached(7);
        fake_printk("es9038_test write index:7,data:0x%02X (merged -> 0x%02X)", val, dcache[7]);
        return;
    }
    if (reg == 13) {                       /* VER 52: the MERGE13 cave - the patch folds [7:5] into the cache */
        dcache[13] = (dcache[13] & 0x1F) | (val & 0xE0);
        n_i2c_tries++;
        if (fake_rails) { chip[13] = dcache[13]; n_i2c_writes++; }   /* the merged byte is what lands */
        fake_printk("es9038_test write index:13,data:0x%02X (merged -> 0x%02X)", val, dcache[13]);
        return;
    }
    n_i2c_tries++;
    if (!fake_rails) { fake_printk("es9038_test write index:%d,data:0x%02X NACK", reg, val); return; }
    n_i2c_writes++;
    chip[reg] = (uint8_t)val;
    if (reg == 32) { ld_stage = (val & 0x80) ? 1 : 0; ld_idx = val & 0x7F; }
    if (reg >= 33 && reg <= 36) ld_bytes[reg - 33] = (uint8_t)val;
    if (reg == 37) {
        if (val & 0x02)                    /* prog_we pulse: commit the pending word */
            fake_ram[ld_stage][ld_idx] = ld_bytes[0] | (uint32_t)ld_bytes[1] << 8
                                     | (uint32_t)ld_bytes[2] << 16 | (uint32_t)ld_bytes[3] << 24;
    }
    fake_printk("es9038_test write index:%d,data:0x%02X", reg, val);
}

/* the raw es9038_test single-field read ("R"): the read printks to dmesg */
static void fake_test_read(int reg)
{
    if (fake_rails)
        /* 206r3 (§29.12): the device-captured format - the kernel prints the
         * value %X-style with NO zero padding ("data:0x5" engaged, "data:0x0"
         * clear).  The 206r2 model's %02X and the mod's literal "data:0x05"
         * matched EACH OTHER but not the silicon - the shared assumption the
         * 206r2 flash session caught. */
        fake_printk("es9038_i2c_read  index:%d,data:0x%X", reg, chip[reg]);
    else
        fake_printk("es9038_i2c_read  index:%d i2c transfer error (NACK)", reg);
}

/* the Digital Filter put (0x8034bc14) + the mod's cave dispatch, as decoded */
static unsigned long n_cset9;              /* VER 54: IIR-cave cset counter (the volume-restore proof) */
static void fake_df_cset(int v)
{
    if (v < 0 || v > 12) return;
    if (v >= 9) n_cset9++;                  /* VER 54: every 9+iir volume/iir-restore cset */
    if (v == 5) return;                            /* the stock shape-5 skip */
    if (v < 8) {                                   /* the stock shape path */
        dcache[7] = (dcache[7] & 0x1F) | ((v & 7) << 5);
        int s1 = dcache[16], s2 = dcache[17];
        fake_set_ch1(0xFF); fake_set_ch2(0xFF);
        n_i2c_tries++; if (fake_rails) { chip[37] = 0x00; n_i2c_writes++; }   /* the sb-zero scratch byte */
        fake_write_cached(7);
        fake_set_ch1(s1); fake_set_ch2(s2);
        return;
    }
    if (v == 8) {                                   /* the NOS cave (device-proven) */
        int s1 = dcache[16], s2 = dcache[17];
        fake_set_ch1(0xFF); fake_set_ch2(0xFF);
        fake_fir_init();
        fake_write_cached(7);
        fake_set_ch1(s1); fake_set_ch2(s2);
        return;
    }
    /* 9..12: the IIR cave - unconditional (§29.9: no same-value skip) */
    int s1 = dcache[16], s2 = dcache[17];
    dcache[7] = (dcache[7] & 0xF9) | (uint8_t)((v - 9) << 1);
    fake_set_ch1(0xFF); fake_set_ch2(0xFF);
    fake_write_cached(7);
    fake_set_ch1(s1); fake_set_ch2(s2);
}

/* the Set Dpll put: reg 12 high nibble, low (DSD) nibble from the cache */
static void fake_dpll_cset(int v)
{
    dcache[12] = (dcache[12] & 0x0F) | (uint8_t)((v & 0x0F) << 4);
    fake_write_cached(12);
}

static void fake_chip_reset(int rails)
{
    memset(chip, 0, sizeof chip);
    memset(dcache, 0, sizeof dcache);
    memset(fake_ram, 0, sizeof fake_ram);
    chip[7] = dcache[7] = 0x40;            /* the stock baseline: shape 2 */
    chip[12] = dcache[12] = 0xFA;
    chip[13] = dcache[13] = 0xC0;
    fake_rails = rails;
    n_i2c_writes = n_i2c_tries = 0;
    fake_dmesg_len = 0; fake_dmesg[0] = 0;
    fake_T[0] = 0;
}

/* ---------------- the mini-shell: execute the mod's sh() commands --------
 * The vocabulary the mod actually uses (fir.sh, the readback one-liners,
 * the row workers' amixer/es9038_test commands).  Unknown verbs are counted
 * and no-op'd - the interpreter must be robust to new commands, never crash.
 * usleep/sleep are no-ops: tests stay fast. */
static int fake_parse_int(const char *s, const char **end)
{
    while (*s == ' ') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    int v = 0, any = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        while (*s && isxdigit((unsigned char)*s)) { int d = *s; v = v * 16 + (isdigit((unsigned char)d) ? d - '0' : (tolower(d) - 'a' + 10)); s++; any = 1; }
    } else {
        while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; any = 1; }
    }
    if (end) *end = s;
    return any ? (neg ? -v : v) : -1;
}

static void fake_dmesg_grep(const char *pat, const char *path, int append, int tail_only)
{
    /* dmesg | grep -a 'PAT' [| tail -n 1] > path.  VER 52: the mod's
     * two-pass engagement verify counts the lines, so a NO-tail command
     * must write EVERY matching line - the tail form still writes the
     * last one only. */
    FILE *f = fopen(path, append ? "a" : "w");
    if (!f) return;
    char last[256] = "";
    size_t pl = strlen(pat);
    for (char *p = fake_dmesg, *nl; p && *p; p = nl ? nl + 1 : NULL) {
        nl = strchr(p, '\n');
        size_t l = nl ? (size_t)(nl - p) : strlen(p);
        if (l >= pl && memmem(p, l, pat, pl)) {
            if (tail_only) {
                size_t c = l < sizeof last - 1 ? l : sizeof last - 1;
                memcpy(last, p, c); last[c] = 0;
            } else {
                fwrite(p, 1, l, f); fputc('\n', f);
            }
        }
        if (!nl) break;
    }
    if (tail_only) { fputs(last, f); if (last[0]) fputc('\n', f); }
    fclose(f);
}

/* ---------------- 207 Phase 0: the conformance trace ---------
 * Conformance mode ("scale-harness conformance <script>") executes ONE
 * script through fake_sh_run and emits normalized TRACE records for
 * diffing against real dash + tests/fakebin (tests/oracle/run_oracle.py).
 * The records mirror the fakebin stubs' logs: `NAME args` with shell
 * quoting removed (quotes are syntax; the stubs see argv), except
 * echo-to-$T which becomes `node <reg> 0x<val>` (the node paths differ
 * between the two worlds).  The KNOWN model divergences (|| both-sides,
 * per-script status, no set -e abort — the three known fake-shell defects) are
 * EXPECTED FAILURES in the oracle ledger, not surprises. */
static int conf_trace;
static void conf_emit(const char *fmt, ...)
{
    if (!conf_trace) return;
    va_list ap;
    va_start(ap, fmt);
    fputs("TRACE ", stdout);
    vprintf(fmt, ap);
    putchar('\n');
    va_end(ap);
}
/* record p as the argv a real shell would pass: shell syntax removed -
 * single quotes, and [0-9]*> / >> redirect tokens with their target word
 * (`usleep 200000 2>/dev/null` records as `usleep 200000`: the stub's $*
 * never sees the redirect, so the trace must not either - caught by the
 * conformance oracle's fir_prelude case, Phase 0). */
static void conf_emit_argv(const char *p)
{
    char q[512];
    size_t n = 0;
    const char *s = p;
    while (*s) {
        if (*s == '\'') { s++; continue; }                /* quoting syntax */
        if ((s == p || s[-1] == ' ') &&
            (*s == '>' || (isdigit((unsigned char)*s) && s[1] == '>'))) {
            while (isdigit((unsigned char)*s)) s++;
            if (*s == '>') { s++; if (*s == '>') s++; }
            while (*s == ' ') s++;
            while (*s && *s != ' ') s++;                 /* the target word */
            continue;
        }
        if (n < sizeof q - 1) q[n++] = *s;
        s++;
    }
    while (n && q[n - 1] == ' ') n--;                     /* trailing space */
    q[n] = 0;
    conf_emit("%s", q);
}

static void firchar_write(int v);           /* the mod include is below */
static void fake_sh_run(const char *cmd);  /* the script-file verb below */

static void fake_run_one(char *line)
{
    /* strip trailing newline/CR */
    for (char *e = line + strlen(line); e > line && (e[-1] == '\n' || e[-1] == '\r'); e--) e[-1] = 0;
    const char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p || *p == '#') return;
    if (!strncmp(p, "T=", 2)) { snprintf(fake_T, sizeof fake_T, "%s", p + 2); return; }
    /* 207 Phase 0 (caught by the oracle's sh_subscript case): the
     * script-file form INSIDE a script - `sh <path>` - executes the file
     * in a real shell; previously only fake_sh_run's one-liner entry
     * (the mod's sh("sh ...") call) handled it and a script-embedded
     * line fell to unknown.  Recursion is safe: fake_sh_run strdups its
     * source before iterating, so the shared buffer can be reused at
     * every depth. */
    if (!strncmp(p, "sh ", 3)) {
        static char sbuf[70000];
        FILE *f = fopen(p + 3, "r");
        if (!f) { n_unknown_cmds++; return; }
        size_t n = fread(sbuf, 1, sizeof sbuf - 1, f);
        fclose(f);
        sbuf[n] = 0;
        fake_sh_run(sbuf);
        return;
    }
    if (!strncmp(p, "usleep", 6) || !strncmp(p, "sleep", 5)) { conf_emit_argv(p); return; }     /* no-op: tests stay fast */
    if (!strncmp(p, "set ", 4)) return;   /* VER 53: fir.sh's `set -e` fail-fast switch - a shell level no-op */
    if (!strncmp(p, "killall", 7) || !strncmp(p, "cp ", 3) ||
        !strncmp(p, "sync", 4) || !strncmp(p, "amixer cget", 11)) { conf_emit_argv(p); return; }
    if (!strncmp(p, "dmesg", 5)) {                                      /* the readback pipeline */
        conf_emit("dmesg");
        const char *g = strstr(p, "grep -a '");
        if (g) {
            char pat[64]; const char *s = g + 9; size_t n = 0;
            while (*s && *s != '\'' && n < sizeof pat - 1) pat[n++] = *s++;
            pat[n] = 0;
            const char *arrow = strstr(p, ">> ");
            fake_dmesg_grep(pat, arrow ? arrow + 3 : (strstr(p, "> ") + 2), !!arrow, !!strstr(p, "tail -n 1"));
        }
        return;
    }
    if (!strncmp(p, "amixer", 6)) {                                     /* amixer [-q] cset NAME V */
        const char *nm = strstr(p, "name='");
        const char *sp = strrchr(p, ' ');
        if (!nm || !sp) { conf_emit("unknown %s", p); n_unknown_cmds++; return; }
        conf_emit_argv(p);
        int v = fake_parse_int(sp + 1, 0);
        if (!strncmp(nm, "name='ES9038_PRO Digital Filter'", 31)) fake_df_cset(v);
        else if (!strncmp(nm, "name='ES9038_PRO Set Dpll'", 26)) fake_dpll_cset(v);
        else n_unknown_cmds++;
        return;
    }
    if (!strncmp(p, "echo ", 5)) {                                      /* echo ["R V"|R] > $T|path */
        const char *s = p + 5;
        int reg, val = -1;
        if (*s == '"') { s++; reg = fake_parse_int(s, &s); while (*s == ' ') s++; val = fake_parse_int(s, &s); }
        else reg = fake_parse_int(s, &s);
        const char *arrow = strstr(s, ">> ");
        const char *tgt0 = arrow ? arrow + 3 : strstr(s, "> ");
        if (!tgt0) { n_unknown_cmds++; return; }
        const char *tgt = arrow ? arrow + 3 : tgt0 + 2;   /* past the "> " */
        char path[256];
        if (!strncmp(tgt, "$T", 2)) snprintf(path, sizeof path, "%s", fake_T);
        else snprintf(path, sizeof path, "%s", tgt);
        while (*path == ' ') memmove(path, path + 1, strlen(path));
        if (val >= 0) {
            if (!strcmp(path, TESTNODE)) { conf_emit("node %d 0x%02x", reg, val); fake_test_write(reg, val); }
            else n_unknown_cmds++;
        } else {
            if (!strcmp(path, TESTNODE)) { conf_emit("noderead %d", reg); fake_test_read(reg); }
            else n_unknown_cmds++;
        }
        return;
    }
    conf_emit("unknown %s", p);
    n_unknown_cmds++;
}

/* VER 54: the mid-window pick seam - when a sh()
 * command containing h_pick_during_sub runs, a "concurrent" picker commits
 * firchar = h_pick_during_val FIRST (one-shot).  The real race the give-up
 * re-check closes is a pick landing between the last failed tick and the
 * give-up; the fake shell is synchronous, so the injection point is the
 * reconcile's own saved-shape cset inside the final tick - the state moves
 * while the boot loop holds the lock, exactly the interleaving the
 * re-check must survive. */
static const char *h_pick_during_sub;
static int h_pick_during_val;
static void firchar_write(int v);           /* the mod include is below */

static void fake_sh_run(const char *cmd)
{
    if (!cmd) return;
    if (h_pick_during_sub && strstr(cmd, h_pick_during_sub)) {
        firchar_write(h_pick_during_val);   /* the "concurrent" pick commits */
        h_pick_during_sub = NULL;           /* one-shot */
    }
    static char buf[70000];
    const char *src = cmd;
    if (!strncmp(cmd, "sh ", 3)) {                   /* run a script file */
        FILE *f = fopen(cmd + 3, "r");
        if (!f) { LOG("sh: cannot open %s", cmd + 3); return; }
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[n] = 0;
        LOG("sh: executing script %s (%u bytes)", cmd + 3, (unsigned)n);
        src = buf;
    }
    if (!src) return;
    /* scripts are newline-separated; one-liners may chain with ';'
     * VER 53: the `A || B` fallback form (fir.sh's saved-NOS close) is
     * split and BOTH alternatives are executed - the per-command failure
     * lives at the sh() status level (the waitpid seam above), not inside
     * the fake executor, and with the first alternative "succeeding" the
     * real shell runs only A: the model's both-run end state matches A's
     * (B is the volume-restore cave, which is idempotent after A).
     * The split matches the LITERAL "||" only - a strtok on "|" would
     * shred the `dmesg | grep` pipeline and silently kill every
     * readback grep (caught by the round-2 debugging). */
    char *lines = strdup(src), *lsave = 0;
    for (char *line = strtok_r(lines, "\n", &lsave); line; line = strtok_r(NULL, "\n", &lsave)) {
        /* 207 Phase 0 (caught by the conformance oracle): a
         * comment line is skipped WHOLE - dash consumes it to end of
         * line, so a ';' inside comment text must never split into a
         * "command" (the old flow ran `only its abort` from a case's
         * comment).  A '#' AFTER a real command still costs nothing:
         * the verb match consumes the line before the tail is looked
         * at. */
        char *c = line;
        while (*c == ' ' || *c == '\t') c++;
        if (*c == '#') continue;
        char *parts = strdup(line), *psave = 0;
        for (char *tok = strtok_r(parts, ";", &psave); tok; tok = strtok_r(NULL, ";", &psave)) {
            char *alt = tok;
            while (alt) {
                char *bar = strstr(alt, "||");
                char *next = bar ? bar + 2 : NULL;
                if (bar) {
                    *bar = 0;
                    /* trim the first alternative's tail: the space before
                     * "||" would otherwise become the amixer value's
                     * strrchr anchor and parse as 0 (the shape-0 path!) */
                    while (bar > alt && (bar[-1] == ' ' || bar[-1] == '\t')) { *--bar = 0; }
                }
                fake_run_one(alt);
                alt = next;
            }
        }
        free(parts);
    }
    free(lines);
}

/* shim: the vfork-based spawn is device-proven but cannot run under
 * qemu-user (clone(CLONE_VM|CLONE_VFORK)); log the command instead - and
 * 206r2: execute it against the fake ES9038PRO model above.
 * Include <sys/wait.h>/<spawn.h> first so the headers' own prototypes
 * are parsed before these call-site macros exist. */
static int fake_posix_spawn(pid_t *restrict pid, const char *restrict path,
                            const void *fa, const void *attr,
                            char *const argv[restrict], char *const envp[restrict])
{
    (void)path; (void)fa; (void)attr; (void)envp;
    LOG("sh: %s %s \"%s\"", argv[0], argv[1], argv[2] ? argv[2] : "");
    snprintf(last_sh_cmd, sizeof last_sh_cmd, "%s", argv[2] ? argv[2] : "");
    fake_sh_run(argv[2]);
    *pid = 1;
    return 0;
}
#define posix_spawn(p, pa, fa, at, av, ev) fake_posix_spawn((p), (pa), (fa), (at), (av), (ev))
/* VER 53: the sh() STATUS seam.  VER 52's
 * waitpid interposer hard-coded status 0, so every failure branch in the
 * mod (the -2 cave-cset path, the script-failed path, the Standard
 * failure handling, the reconcile) was UNTESTABLE - the branches could
 * never run.  Now the status is derived from the command fake_posix_spawn
 * just executed: h_sh_exit_code << 8 when the command contains
 * h_sh_fail_sub (NULL = no command fails), else 0.  WIFEXITED/WEXITSTATUS
 * decode it exactly like a real exit status. */
static int h_sh_exit_code;                 /* the exit code failing commands report (0 = none) */
static const char *h_sh_fail_sub;          /* the substring selecting WHICH commands fail */
static int h_wait_status(const char *cmd)
{
    if (h_sh_exit_code && (!h_sh_fail_sub || (cmd && strstr(cmd, h_sh_fail_sub))))
        return h_sh_exit_code << 8;
    return 0;
}
#define waitpid(p, s, o)                   ((void)(p), *(s) = h_wait_status(last_sh_cmd), (void)(o), 0)
#define posix_spawnattr_init(a)            ((void)(a), 0)
#define posix_spawnattr_setflags(a, f)     ((void)(a), 0)
#define posix_spawnattr_destroy(a)         ((void)(a), 0)

/* VER 52: the sysfs-node per-write model.  The real es9038_test node
 * processes EVERY write at close time; a scratch file can only model ONE
 * pending write (the next "w" open truncates the first - boot_audio_apply
 * writes reg 7 AND reg 13 back-to-back and the model silently lost the
 * first).  fopen/fclose are interposed across the mod include: a close of
 * the TESTNODE file drains + truncates it immediately.  The interposers
 * are #undef'd right after the include, so the harness's own I/O (and
 * the mini-shell's) is untouched, and every other path is a passthrough. */
static FILE *h_node_file;
static int h_fail_testnode;                  /* VER 54: make the mod's es9038_test fopen fail (the reg-13 failure seam) */
/* 207 Phase 3 §5 step 4: the FAKE KERNEL FIR ABI.  DPSMOD_FIR_SYSFS_ROOT
 * (defined above, before the mod include) points the mod's ABI nodes at
 * a scratch dir; h_fopen redirects fir_apply writes to a scratch record
 * and h_fclose runs the fake kernel's write() - the same per-write
 * sysfs semantics the TESTNODE models.  The fake validates the record
 * (magic/abi/flags/words/crc - using the MOD's own crc helper), applies
 * the table (identified by its stage-1 image), and writes fir_status
 * with the documented keys.  Fault knobs: fabi_reject (the record
 * refused at write(): nothing ran), fabi_i2c_fail (a mid-transaction
 * failure: the txn ran, the state unchanged), fabi_fail_volumes (the
 * degraded volume restore: applied but not clean). */
static FILE *h_abi_file;
static struct {
    int active, personality, reg37, last_error, volumes_restored, generation;
} fabi;
static int fabi_reject, fabi_i2c_fail, fabi_fail_volumes, fabi_writes;
static int fabi_on_close(void);
static void fabi_status_write(void);
static FILE *h_fopen(const char *path, const char *mode);
static int   h_fclose(FILE *f);
#define fopen(p, m)  (h_fopen(p, m))
#define fclose(f)    (h_fclose(f))

/* the real mod source (single TU; DPSMOD_FINAL compiles the logging out) */
/* 207 Phase 1 (step 3): the reconciler seam - the harness ALWAYS tests
 * the full build (the state/reconciler core + the legacy backend
 * adapters compile into the mod TU); the SHIPPED build stays seam-off
 * and byte-identical until the 207 pair. */
#define DPSMOD_RECONCILER 1          /* the pair flip made this the TU's
                                      * default too - kept as documentation
                                      * of the harness's armed build *//* 207 Phase 3: the fake ABI nodes live in the scratch state tree (the
 * device node path is provisional until the driver layout analysis) */
#define DPSMOD_FIR_SYSFS_ROOT MODDIR "/firabi"
#include "libdpsmod_trace.c"

#undef fopen
#undef fclose

static FILE *h_fopen(const char *path, const char *mode)
{
    if (h_fail_testnode && strcmp(path, TESTNODE) == 0) return NULL;   /* VER 54: the reg-13 apply-failure seam */
    if (strcmp(path, DPSMOD_FIR_SYSFS_ROOT "/fir_apply") == 0) {
        /* the fake kernel node: the record lands in the scratch, the
         * transaction runs at close (h_fclose) */
        FILE *f = fopen(DPSMOD_FIR_SYSFS_ROOT "/req.bin", mode);
        if (f) h_abi_file = f;
        return f;
    }
    FILE *f = fopen(path, mode);
    if (f && strcmp(path, TESTNODE) == 0) h_node_file = f;
    return f;
}

static int h_fclose(FILE *f)
{
    if (f && f == h_abi_file) {
        h_abi_file = NULL;
        fflush(f);
        int rc = fclose(f);               /* the real close */
        if (rc != 0) return rc;
        return fabi_on_close() ? EOF : 0; /* the fake kernel's write() result */
    }
    if (f && f == h_node_file) {
        fflush(f);
        h_node_file = NULL;
        fake_drain_testnode();               /* apply this write NOW - the real node does */
        FILE *z = fopen(TESTNODE, "w");      /* truncate: no stale pending write survives */
        if (z) fclose(z);
    }
    return fclose(f);
}

/* ---------------- the fake kernel FIR ABI (Phase 3 §5 step 4) -----------
 * The fake's write() semantics mirror the kernel FIR driver: the record is
 * validated whole (a malformed record fails the WRITE - nothing ran), a
 * valid transaction bumps the generation, and the outcome lands in
 * fir_status.  khw_crc_update and fir_tab come from the mod TU above:
 * ONE crc definition, and the table identity is what the fake kernel
 * would actually have loaded. */
static void fabi_status_write(void)
{
    char p[300];
    snprintf(p, sizeof p, "%s/fir_status", DPSMOD_FIR_SYSFS_ROOT);
    FILE *f = fopen(p, "w");
    if (!f) return;
    fprintf(f,
            "abi=%d\n"
            "active=%d\n"
            "personality_id=%d\n"
            "reg37=%d\n"
            "table_crc=%u\n"
            "last_error=%d\n"
            "volumes_restored=%d\n"
            "generation=%d\n",
            DPSMOD_FIR_ABI, fabi.active, fabi.personality, fabi.reg37,
            0u, fabi.last_error, fabi.volumes_restored, fabi.generation);
    fclose(f);
}

static int fabi_on_close(void)
{
    struct dpsmod_fir_req req;
    char p[300];
    snprintf(p, sizeof p, "%s/req.bin", DPSMOD_FIR_SYSFS_ROOT);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    size_t n = fread(&req, 1, sizeof req, f);
    fclose(f);
    fabi_writes++;
    if (n != sizeof req || req.magic != DPSMOD_FIR_MAGIC ||
        req.abi != DPSMOD_FIR_ABI ||
        (req.flags & ~(DPSMOD_FIR_F_APPLY | DPSMOD_FIR_F_REVERT)) ||
        req.stage1_words != DPSMOD_FIR_STAGE1_WORDS ||
        req.stage2_words != DPSMOD_FIR_STAGE2_WORDS || fabi_reject) {
        fabi.last_error = -22;              /* EINVAL: the record refused */
        fabi_status_write();
        return -1;                          /* write() fails: NOTHING ran */
    }
    int which = req.personality_id;   /* the kernel is NAMED - it cannot
                                       * identify a table by image (it has
                                       * no copy of the dispatch); the
                                       * payload consistency check below is
                                       * test-only strictness that keeps the
                                       * harness's chip-model assertions
                                       * honest about what the mod sends */
    if (req.flags & DPSMOD_FIR_F_APPLY) {
        unsigned want = ~khw_crc_update(
            khw_crc_update(0xFFFFFFFFu, req.stage1, sizeof req.stage1),
            req.stage2, sizeof req.stage2);
        if (req.crc32 != want) {
            fabi.last_error = -74;          /* EBADMSG: the payload failed the crc */
            fabi_status_write();
            return -1;
        }
        if (which < 1 || which > 6 || !fir_tab[which] ||
            memcmp(req.stage1, fir_tab[which], sizeof req.stage1) ||
            memcmp(req.stage2, fir_stage2, sizeof req.stage2)) {
            fabi.last_error = -22;          /* an unknown/named-wrong table */
            fabi_status_write();
            return -1;
        }
    } else if (which != 0) {
        fabi.last_error = -22;              /* REVERT must name no personality */
        fabi_status_write();
        return -1;
    }
    fabi.generation++;                      /* the transaction STARTS */
    if (fabi_i2c_fail) {
        /* the first chip write failed mid-transaction: the chip state is
         * UNCHANGED (the prev engagement survives), the restore never ran */
        fabi.last_error = -121;             /* EREMOTEIO-ish */
        fabi.volumes_restored = 0;
        fabi_status_write();
        return 0;
    }
    if (req.flags & DPSMOD_FIR_F_REVERT) {
        fabi.active = 0;
        fabi.personality = 0;
        fabi.reg37 = 0;
    } else {
        fabi.active = 1;
        fabi.personality = which;
        fabi.reg37 = 5;
    }
    fabi.last_error = 0;
    fabi.volumes_restored = fabi_fail_volumes ? 0 : 1;
    fabi_status_write();
    return 0;                               /* the write landed; the STATUS
                                             * tells the transaction verdict */
}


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

static int stub_fail_dlg_create;      /* VER 53: make lg_create_object(lg_dialog_msg) fail */

static void *stub_lg_create_object(int cls, const void *name)
{
    const char *n = (const char *)name;
    LOG("lg_create_object(cls=%d, \"%s\")", cls, n);
    if (!strcmp(n, "lg_dialog_msg")) {
        if (stub_fail_dlg_create) { LOG("lg_create_object: failing on request"); return NULL; }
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

static int stub_fail_images;        /* 206r2 test seam: make every image load fail */
static int stub_fail_img_at = -1;   /* 207 §9.5: fail ONLY the Nth load attempt (-1: off) */
static unsigned n_img_attempts;                /* load ATTEMPTS (failures included) */
static unsigned n_img_loads, n_img_unloads;   /* VER 53: the leak gate - loads must balance unloads */

static void *stub_lg_image_load(const char *path, int cmode)
{
    LOG("lg_image_load(\"%s\", %d) -> fake bitmap", path, cmode);
    CHECK(cmode == 0, "image_load: expected cmode 0");
    if (stub_fail_images) {
        LOG("lg_image_load: failing on request (stub_fail_images)");
        return NULL;
    }
    if (stub_fail_img_at >= 0 && (int)n_img_attempts == stub_fail_img_at) {
        LOG("lg_image_load: the %dth attempt fails on request (stub_fail_img_at)",
            stub_fail_img_at);
        return NULL;
    }
    n_img_attempts++;
    n_img_loads++;                   /* VER 53: the leak gate's counter */
    return fake_obj(0);
}
static void stub_lg_image_unload(void *bmp) { LOG("lg_image_unload(%p)", bmp); n_img_unloads++; }

/* lg_get_res_str (0x41e020): the reel's stock turntable resource path.
 * The hd loader derives its frame paths from this (strip "1.png", keep
 * the separator, append "hdNN.png") - the fake hands it the REAL stock
 * string so the derivation runs against the device's actual shape.
 * stub_bad_res_str switches to a path the loader's validation refuses
 * (no "1.png" head) - the 207 §9.5 scenario C. */
static int stub_bad_res_str;
static char *stub_lg_get_res_str(int id, char *buf)
{
    LOG("lg_get_res_str(%d)", id);
    CHECK(id == 123, "get_res_str: expected the turntable resource id 123");
    if (stub_bad_res_str) { strcpy(buf, "z:\\litegui\\theme1\\playing\\turntable\\reel.png"); return buf; }
    strcpy(buf, "z:\\litegui\\theme1\\playing\\turntable\\1.png");
    return buf;
}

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

static int sds_key = -1, sds_val = -1;             /* VER 52: the last lg_system_data_set call (filt_apply asserts) */
static int stub_data_set(int key, int val)         { LOG("lg_system_data_set(%d, %d)", key, val); sds_key = key; sds_val = val; return 0; }

/* ---------------- event helper ---------------- */
struct ev { int pad; int phase; int code; };
static void write_state(const char *name, const char *val);  /* defined with the scenarios; main seeds state too */
static void press(int phase, int code)
{
    struct ev e = { 0, phase, code };
    void *content = *(void **)((char *)cur_dlg + 0x28);
    int r = scale_key(content, &e);
    LOG("scale_key(phase=%d code=%d) -> %d", phase, code, r);
}

/* 207 step 4: the keymap interposers' raw backends, wired in main BEFORE
 * any scenario (prototypes - the definitions live with km_scenario below).
 * read()/close() anywhere in this TU bind to the keymap wrappers
 * (keymap.inc), and their km_resolve lazily dlsym(RTLD_NEXT,...)s the
 * real functions.  On the device that runs under the dynamic linker;
 * in this STATIC binary it is fatal: musl's dlsym is PIC-compiled (gp
 * derived from t9 per the o32 convention) while the non-PIC callers
 * jal it directly without setting t9, so the first km_resolve loads
 * its GOT slot through a garbage gp and jumps to a low address (the
 * rows_206 FIR-picker crash: the first TU-level close() ever was the
 * state layer's atomic write).  Pre-wiring the statics makes km_resolve's
 * guarded dlsym a no-op for the whole run; km_scenario re-assigns the
 * same pair in its own leg. */
static ssize_t km_raw_read(int fd, void *b, size_t n);
static int km_raw_close(int fd);

int main(int argc, char **argv)
{
    real_read = km_raw_read;            /* the km statics live in this TU */
    real_close = km_raw_close;          /* (no dlsym chain in a static binary) */

    /* ---- 207 Phase 0: the conformance oracle mode ----------
     * usage: scale-harness conformance <script.sh> [fail_substring] [fail_rc]
     * Executes the script text through fake_sh_run (the mini-shell) and
     * prints the normalized TRACE records plus the waitpid-seam status —
     * tests/oracle/run_oracle.py diffs this against real dash + fakebin.
     * The known model divergences are EXPECTED FAILURES in the ledger. */
    if (argc >= 3 && !strcmp(argv[1], "conformance")) {
        static char cbuf[70000];
        FILE *f = fopen(argv[2], "r");
        if (!f) { printf("CONFORMANCE cannot open %s\n", argv[2]); return 2; }
        size_t n = fread(cbuf, 1, sizeof cbuf - 1, f);
        fclose(f);
        cbuf[n] = 0;
        if (argc >= 5) { h_sh_fail_sub = argv[3]; h_sh_exit_code = atoi(argv[4]); }
        mkdir(MODDIR, 0755);
        unlink(MODDIR "/es9038_test");     /* hygiene: the dash side's FIFO */
        conf_trace = 1;
        fake_sh_run(cbuf);
        printf("RC %d\n", h_wait_status(cbuf) >> 8);
        printf("CONFORMANCE DONE\n");
        return 0;
    }

    /* 206r4: the kmem seam's unity-pulse source (the tables live in the
     * mod include below this point in the TU) */
    fake_unity_tbl = fir_nos_pulse;
    unlink(MODDIR "/kmem.bin");      /* every run starts with no kernel-table
                                       file: an absent /dev/mem must force the
                                       script fallback (the scenarios seed it
                                       via kmem_recreate = the hunk-9 state) */
    /* VER 53: the data-33 hooks default to the
     * no-hooks state.  The raw orig_get constant (the player's real
     * lg_system_data_get) is unmapped-ish in the harness - calling it
     * from the new reconcile paths (a failed apply with no stub set)
     * executed a NOP-slide through the mapped region and "returned" by
     * luck.  NULL is the guarded default everywhere in the mod
     * (`orig_get ? orig_get(33) : -1`); the scenarios that need data 33
     * set the stub explicitly. */
    orig_get = NULL;
    orig_tv = NULL;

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
    unlink(MODDIR "/fir37");        /* 206r2: the reapply readback scratch */
    unlink(MODDIR "/irqs");         /* 206r2: the /proc/interrupts fixture */
    unlink(MODDIR "/fps");         /* 206r2: the animation fps state */
    unlink(MODDIR "/jit");         /* 206r2: the reg-13 rows' state files */
    unlink(MODDIR "/dith");
    unlink(MODDIR "/thd");
    unlink(MODDIR "/kmemgate");    /* VER 54: the persisted kernel-table gate - every run starts clean */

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
    put_trampoline(0x41e020, stub_lg_get_res_str); /* the reel's resource path (hd_load/chunk) */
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
    write_state("iir", "0");   /* 206r3: absent now means the stock 50 (idx 1) - seed 47.44 so the full-range walk stays 0->1->2->3 */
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
    /* 207 step 4 (the scale-axis conversion): the moves ride the reconciler
     * now - assert the committed surface and the transitional legacy
     * mirror, not just the dialog-local sc.cur. */
    CHECK(g_actx.committed.iir == 0, "the scale walk committed through the reconciler (iir == 0)");
    CHECK(flag_state(MODDIR "/iir", -99) == 0, "the legacy iir mirror file tracks the commits");
    CHECK(n_cset9 >= 4, "the IIR cave csets were emitted (%u)", n_cset9);
    printf("== repeat phases also move ==\n");
    press(3, 8); CHECK(sc.cur == 1, "cur==1 after phase-3 NEXT");

    printf("== the opening-release guard then close ==\n");
    /* 207 (report §33.6, THE production flow since the pair flip): the
     * TOKEN-based opening-release swallow.  The retired 400 ms window
     * let a long ENTER hold's late release close the freshly opened
     * dialog ("long ENTER hold must not close").  The swallow is not
     * a time window at all: */
    scale_open_ms = now_ms() - 5000;    /* pretend the opening hold was LONG */
    press(2, 16);                       /* the late opening release */
    CHECK(scale_active == 1, "a LONG ENTER hold's release is still swallowed (no instant close)");
    press(2, 16);                       /* the immediate second one: swallowed too? no -
                                           the token was consumed above */
    CHECK(scale_active == 0, "the NEXT ENTER release is a real pick: closes");
    CHECK(sc.dlg == 0, "sc.dlg cleared");
    /* the immediate-release case in the second cycle below */
    usleep(500 * 1000);                 /* scale_open's 400 ms parallel-path debounce */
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
    /* 207 step 4: the DPLL axis committed through the reconciler too */
    CHECK(g_actx.committed.dpll == dpll_val[sc.cur],
          "the DPLL scale walk committed through the reconciler (dpll == %d)", dpll_val[sc.cur]);
    CHECK(flag_state(MODDIR "/dpll", -99) == dpll_val[sc.cur],
          "the legacy dpll mirror file tracks the commits");
    printf("== close and reopen debounce ==\n");
    press(2, 16);                       /* the opening release - IMMEDIATE this time */
    CHECK(scale_active == 1, "the immediate opening release is swallowed too");
    press(2, 16);                       /* the next one closes */
    CHECK(scale_active == 0, "closed");
    usleep(500 * 1000);                 /* scale_open's 400 ms parallel-path debounce
                                           (ages it for the next section's reopen) */
    /* 207 step 4 (the scale-axis conversion): the FAILURE contract through
     * the converted picker path - a failing DPLL cset keeps BOTH surfaces
     * (the reconciler's kept-prev committed state + the untouched legacy
     * mirror file), the VER 54 coherence rule as a reconciler property. */
    {
        int before_v = flag_state(MODDIR "/dpll", dpll_val[sc.cur]);
        h_sh_exit_code = 1; h_sh_fail_sub = "ES9038_PRO Set Dpll";
        dpll_apply(2);                       /* value 5 - the cset FAILS */
        h_sh_exit_code = 0; h_sh_fail_sub = NULL;
        CHECK(g_actx.committed.dpll == before_v,
              "a failed DPLL request keeps the committed value (kept-prev)");
        CHECK(flag_state(MODDIR "/dpll", -99) == before_v,
              "the mirror file is untouched by the failed request");
    }
    /* VER 53: the leak gate - every bitmap the
     * two open/close cycles loaded (3 per open, row-specific since VER 52)
     * must have been unloaded by the closes. */
    CHECK(n_img_loads == n_img_unloads && n_img_loads >= 6,
          "two full scale cycles: %u loads == %u unloads (no decoded-bitmap leak)", n_img_loads, n_img_unloads);

    printf("== parallel-path open debounce ==\n");
    CHECK(scale_open(9) == 1, "first open goes through");
    CHECK(scale_open(10) == 1, "second open while active must be swallowed, not fail");

    list_scenario();
    rows_206_scenario();
    fake_chip_scenario();          /* 206r2: the fake chip + the script interpreter */
    reapply_scenario();            /* 206r2: the boot-reapply state machine */
    picker_edge_scenario();        /* 206r2: picker wrap/cancel/double-ENTER edges */
    failures_scenario();           /* 206r2: image/data-33/read-only/hd_step/keymap */
    km_scenario();                 /* 206r2: keymap read() translation + SD recheck (§29.11) */
    km_daemon_seam_scenario();      /* 207 flip: the virtual-fd passivity + the daemon flock (§9.4) */
    ver52_fixes_scenario();           /* 206r4 VER 52: the VER-52 fix set (report §29.13) */
    ver53_fixes_scenario();           /* 206r4 VER 53: the VER-53 fix set (report §29.13) */
    ver54_fixes_scenario();           /* 206r4 VER 54: the VER-54 fix set (report §29.13) */
    ver56_fixes_scenario();          /* 207 VER 56: the rails-down pick park (report §35.2, the device round's finding 1) */
    reconciler_legacy_scenario(); /* 207 Phase 1: audio_request over audio_hw_legacy_ops (the §5 end states, both surfaces) */
    reconciler_kernel_scenario(); /* 207 Phase 3 §5 step 4: the kernel FIR ABI selection + route (the fake ABI model) */
    scrobble_cmd_scenario();       /* 206r2: emitted commands + dispatch routing */
    negative_scenario();           /* patch-anchor negative controls + label matrix */

    unlink(MODDIR "/fir37");
    unlink(MODDIR "/irqs");
    unlink(MODDIR "/fps");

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
    /* 207 (report §33.6, the on_create RE): the real screen installs
     * the row-create dispatcher (0x4a5c00) into the listview's +0x98 slot
     * right after wiring the adapter - the fake models it so the
     * structural identification (lv+0x98 == PP_LV_ROW_CREATE - the
     * DPSMOD_UI_V2 arm, production since the pair flip) runs against
     * the same fact the shipped player carries. */
    *(tr_vmethod_t *)(lv + 0x98) = (tr_vmethod_t)(void *)PP_LV_ROW_CREATE;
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

/* v48: UTF-16 string equality (the label comparisons below) + the capture
 * stubs my_tv needs (orig_tv/orig_get are same-TU statics here; the harness
 * never installs the real hooks, so my_tv would call a NULL orig_tv) */
static int u16eq(const uint16_t *a, const uint16_t *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static const uint16_t *cap_text;      /* what the hooked set_textview got */
static int cap_tv(void *obj, int type, const void *text, int extra)
{
    (void)obj; (void)type; (void)extra;
    cap_text = (const uint16_t *)text;
    return 0;
}
static int cap_get_ret = 2;                  /* data 33 value for the label matrix */
static int cap_get(int key) { (void)key; return cap_get_ret; }
static int cap_get_oob(int key) { (void)key; return 99; }   /* data 33 = out of range */

static void rows_206_scenario(void)
{
    printf("== build 206: the row labels read live state ==\n");
    CHECK(row_label(14) == firchar_row_lbl[0], "row 14: Filter Character: Standard (absent file)");
    CHECK(row_label(15) == scrobble_lbl[0], "row 15: Scrobbler: Off (absent file)");

    printf("== the FIR character picker (row 14) ==\n");
    /* VER 53: a live chip for the picker flow -
     * the pick must genuinely ENGAGE (the rails were down before, so every
     * pick's verify failed; VER 52's "leave the state" semantics kept the
     * row title correct anyway, but the rollback contract makes an
     * engaging pick the only way the row-NOS assertions below hold). */
    fake_chip_reset(1);
    kmem_recreate();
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
    /* 206r4: a pick normally rides the /dev/mem kernel-table route (no
     * fir.sh at all).  Remove the seam file to force the FALLBACK - the
     * script path must still be exactly the §29.13 contract, because it is
     * what Standard's disengage and any /dev/mem-less session run. */
    unlink(MODDIR "/kmem.bin");
    fir_apply(2);
    CHECK(count_str(MODDIR "/fir.sh", "echo \"37 0x02\" > $T") == 144,
          "144 prog_we pulses (128 stage-1 + 16 stage-2 words)");
    CHECK(count_str(MODDIR "/fir.sh", "echo \"37 0x04\" > $T") == 2,
          "both stage loops end with the 0x04 ending");
    CHECK(count_str(MODDIR "/fir.sh", "echo \"37 0x05\" > $T") == 1, "one engage (0x05)");
    /* v51 (§29.13): the mute must hit ALL EIGHT volume regs.  The round-7
     * device probe (reg 20 read 0xFF while playback continued at normal
     * level) + the completed setter decode (0x8034b96c's post-epilogue
     * 0x10/0x12 calls) settled the round-5 truncation: the cave's closing
     * cset mutes and restores ALL EIGHT regs from the driver cache, so the
     * full raw mute is exactly invertible - and the 20-23-only mute was
     * inaudible (half the converter set). */
    CHECK(file_contains(MODDIR "/fir.sh", "echo \"16 0xFF\" > $T") &&
          file_contains(MODDIR "/fir.sh", "echo \"17 0xFF\" > $T") &&
          file_contains(MODDIR "/fir.sh", "echo \"18 0xFF\" > $T") &&
          file_contains(MODDIR "/fir.sh", "echo \"19 0xFF\" > $T") &&
          file_contains(MODDIR "/fir.sh", "echo \"20 0xFF\" > $T") &&
          file_contains(MODDIR "/fir.sh", "echo \"21 0xFF\" > $T") &&
          file_contains(MODDIR "/fir.sh", "echo \"22 0xFF\" > $T") &&
          file_contains(MODDIR "/fir.sh", "echo \"23 0xFF\" > $T"),
          "all eight volume regs (16-23) muted raw - the cave restores every one of them");
    {
        char exp[128];
        snprintf(exp, sizeof exp, "amixer -q cset " MIXER " %d", 9 + iir_state());
        CHECK(file_contains(MODDIR "/fir.sh", exp),
              "the IIR-cave volume restore baked in (iir = %d)", iir_state());
    }
    CHECK(file_contains(MODDIR "/fir.sh", "echo \"32 0x7F\" > $T"), "stage-1 idx 0x7F (word 127) present");
    CHECK(file_contains(MODDIR "/fir.sh", "echo \"32 0x8C\" > $T"), "stage-2 idx 0x8C (0x80|12, the 0x77CA8D00 slot) present");

    printf("== v48: row 1 shows the NOS route marker while a character is engaged ==\n");
    static const uint16_t tv_stext[4] = { u'S', u'h', u'p', 0 };
    orig_tv = cap_tv; orig_get = cap_get;          /* capture stubs (same-TU statics) */
    pending = 1;                                  /* armed by the stock row-1 create (my_get(33)) */
    my_tv((void *)0x1234, 8, tv_stext, 1);
    CHECK(cap_text && u16eq(cap_text, u"NOS"), "row 1 label = NOS while firchar engaged");
    firchar_write(0);                              /* Standard: back to the shape name */
    pending = 1;
    my_tv((void *)0x1234, 8, tv_stext, 1);
    CHECK(cap_text && u16eq(cap_text, label_of[2]), "row 1 label = the data-33 shape at Standard");
    orig_tv = NULL; orig_get = NULL;              /* leave the harness's no-hooks state */

    printf("== v48: the Standard pick routes through the same script (muted disengage) ==\n");
    fir_apply(0);
    CHECK(firchar_state() == 0, "firchar state 0 after the Standard pick");
    CHECK(file_contains(MODDIR "/fir.sh", "echo \"37 0x00\" > $T"),
          "Standard: the muted reg37 disengage in the script");
    CHECK(!file_contains(MODDIR "/fir.sh", "echo \"37 0x05\""), "Standard: no engage line");
    CHECK(count_str(MODDIR "/fir.sh", "echo \"32 ") == 0, "Standard: no coefficient upload");

    printf("== cross-row coherence: a Digital Filter pick resets firchar ==\n");
    fake_chip_reset(1);                     /* VER 52: the filt_apply(7) cave check needs live rails */
    kmem_recreate();
    filt_apply(0);                          /* pick Fast Min-Phase in the filter picker */
    fake_drain_testnode();
    CHECK(firchar_state() == 0, "firchar back to Standard after a shape pick");
    CHECK(row_label(14) == firchar_row_lbl[0], "row 14's title back to Standard");
    firchar_write(3);
    filt_apply(7);                         /* the picker's own NOS entry (index 7!) resets it - VER 52:
                                              the old test called filt_apply(8) = REAL OOB UB, testing nothing */
    fake_drain_testnode();                  /* the iir_apply re-assert rides the test node */
    CHECK(firchar_state() == 0, "firchar reset by the stock-NOS pick too");
    CHECK(sds_key == 33 && sds_val == 7, "data 33 = 7 (the saved NOS index)");
    CHECK(chip[37] == 0x05, "the NOS pick engaged the kernel cave (mixer value 8)");
    CHECK((dcache[7] & 0x06) == (iir_state() << 1), "the NOS pick re-asserted the saved IIR (206r3)");
    sds_key = sds_val = -1;
    filt_apply(99);                        /* VER 52: the bounds guard - out-of-range is a no-op, no OOB */
    CHECK(sds_key == -1, "filt_apply bounds guard: nothing executed for index 99");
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

/* ---------------- build 206r2: the fake-chip scenarios (report §29.9) ------
 * The generated fir.sh executes against the fake ES9038PRO + decoded driver
 * model (the block above the mod include): the end state after every apply
 * route is asserted at the REGISTER level.  The round-5 stuck mute is
 * un-catchable by content greps (the 206 script greped fine) and trivially
 * caught here: with the old script, "regs 16/17 untouched" fails. */

static void write_state(const char *name, const char *txt)
{
    char p[256];
    snprintf(p, sizeof p, MODDIR "/%s", name);
    FILE *f = fopen(p, "w");
    if (f) { fputs(txt, f); fclose(f); }
}

static void irq_fixture(unsigned long sum)
{
    char b[256];
    snprintf(b, sizeof b, "           CPU0\n"
        " 12:  %lu  jz-asoc-aic\n"
        " 27:  %lu  pdma_desc\n"
        " 34:  123456  mmc\n", sum - 7, sum + 7);
    write_state("irqs", b);
}

/* reg13_apply()/iir_apply() write the es9038_test node DIRECTLY (fopen,
 * not sh()) - drain the scratch node into the fake chip like the sysfs
 * store handler does ("R V"). */
static void fake_drain_testnode(void)
{
    FILE *f = fopen(TESTNODE, "r");
    if (!f) return;
    char b[64] = {0};
    size_t n = fread(b, 1, sizeof b - 1, f);
    fclose(f);
    if (!n) return;
    int reg = atoi(b);
    const char *sp = strchr(b, ' ');
    fake_test_write(reg, sp ? (int)strtol(sp + 1, 0, 0) : -1);
}

/* the mod's own table pointers, in fir_write_script's order */
static const unsigned int *const fir_tab_of[FIRCHARN] = {
    NULL, fir_nos_pulse, fir_nos_mild, fir_nos_soft, fir_zoh, fir_deep_soft, fir_hiby_ref,
};

static int fake_ram_is(int which)
{
    for (int i = 0; i < 128; i++)
        if (fake_ram[0][i] != fir_tab_of[which][i]) return 0;
    for (int i = 0; i < 16; i++)
        if (fake_ram[1][i] != fir_stage2[i]) return 0;
    return 1;
}

/* (re)create the kmem seam file = the fake kernel's hunk-9 state: the
 * unity pulse AT the table offset.  The real /dev/mem always exists, so
 * the mod opens it WITHOUT O_CREAT - an absent file must force the
 * fallback, exactly like an unopenable /dev/mem.  VER 52: the identity
 * preflight means the file must hold a KNOWN table for the fast path
 * (the mod reads it first and refuses to blind-write) - an empty file
 * now models "wrong address / foreign kernel" = the refused route. */
static void kmem_recreate(void)
{
    FILE *f = fopen(FIR_KMEM_PATH, "wb");
    if (f) {
        if (fseek(f, 0x41d5a4, SEEK_SET) == 0) fwrite(fir_nos_pulse, 4, 128, f);
        fclose(f);
    }
}

/* VER 52: the KM_TEST write seam - the mod's
 * fir_kmem_xfer routes its writes through km_test_kmem_write when
 * KM_TEST is defined (production never defines it: the shipped .so is
 * unchanged).  km_test_fail_swap >= 0 makes the NEXT personality-table
 * write land that many bytes and then fail (the partial-write class);
 * km_test_fail_repair = 1 makes the unity-repair writes fail too (the
 * dead-route class).  VER 53: STICKY until the test code clears it - the
 * route now RETRIES the repair (3 attempts), so a one-shot knob would
 * let attempt 2 succeed and the dead-route class could never latch;
 * the VER 52 defect (never cleared, poisoning every later scenario's
 * repairs) is answered by the scenarios resetting the knobs explicitly. */
int km_test_fail_swap = -1, km_test_fail_repair = 0;
int km_test_stale_repair = 0;               /* VER 54: unity writes "succeed" but write NOTHING - the
                                             * read-back-verified repair must catch the stale bytes
                                             * (a write() return alone never sees this) */
ssize_t km_test_kmem_write(int fd, const void *buf, size_t n)
{
    /* VER 53: classify by the SOURCE OBJECT,
     * not the chunk contents.  VER 52 compared only the first 16 bytes -
     * every stage-1 table begins with 24 zero words, so EVERY personality
     * write was classified as unity (the knobs never bit).  A content
     * compare of the CHUNK is no better: the personality tables differ
     * from the unity pulse only in the first taps, so a RETRY chunk
     * (tbl + done, the tail) is byte-identical to unity's tail and gets
     * misclassified again.  The write kind is a property of the whole
     * transfer, so the seam asks WHICH table object the xfer is writing:
     * inside fir_nos_pulse = a repair, anything else = a personality
     * swap (the mod only ever xfers those two kinds). */
    const unsigned char *u = (const unsigned char *)fir_nos_pulse;
    int is_unity = ((const unsigned char *)buf >= u && (const unsigned char *)buf < u + 128u * 4u);
    if (km_test_fail_swap >= 0 && !is_unity) {
        int take = km_test_fail_swap < (int)n ? km_test_fail_swap : (int)n;
        km_test_fail_swap = 0;                     /* sticky: the loop's retry fails too */
        if (take <= 0) return -1;
        return write(fd, buf, (size_t)take);
    }
    if (km_test_fail_repair && is_unity) {
        return -1;                                  /* sticky: all 3 retry attempts fail */
    }
    if (km_test_stale_repair && is_unity) {
        return n;                                   /* VER 54: reports success, writes nothing - only the repair's
                                                     * read-back compare catches it (the stale-bytes class, report §29.13) */
    }
    if (!is_unity) km_test_fail_swap = -1;         /* a healthy full swap resets the knob */
    return write(fd, buf, n);
}

static void fake_chip_scenario(void)
{
    printf("== the fake chip: the 206r4 kernel-table route runs end to end ==\n");
    fake_chip_reset(1);
    unlink(FIR_KMEM_PATH);          /* a fresh kernel table for the route */
    kmem_recreate();
    fake_set_ch1(0x30); fake_set_ch2(0x2A);      /* the ALSA volume: ch1 != ch2 */
    for (int i = 1; i < FIRCHARN; i++) {
        memset(fake_ram, 0, sizeof fake_ram);
        fir_apply(i);
        CHECK(chip[37] == 0x05, "personality %d: reg 37 engaged by the kernel cave", i);
        CHECK(chip[16] == 0x30 && chip[18] == 0x30 && chip[20] == 0x30 && chip[22] == 0x30,
              "personality %d: ALL FOUR ch1 volume regs restored by the cave (the round-7 flip)", i);
        CHECK(chip[17] == 0x2A && chip[19] == 0x2A && chip[21] == 0x2A && chip[23] == 0x2A,
              "personality %d: all four ch2 volume regs restored", i);
        CHECK(fake_ram_is(i), "personality %d: the cave uploaded OUR table - the kmem swap -> cset 8 chain", i);
    }
    /* the .so restores the unity pulse into the kernel table after every
     * apply - the stock DF->NOS entry must stay honest */
    {
        unsigned int ktbl[128] = {0};
        FILE *kf = fopen(FIR_KMEM_PATH, "rb");
        CHECK(kf != NULL, "the kmem seam file exists after the applies");
        if (kf) {
            CHECK(fseek(kf, 0x41d5a4, SEEK_SET) == 0 &&
                  fread(ktbl, 4, 128, kf) == 128, "the kernel table reads back");
            fclose(kf);
            CHECK(!memcmp(ktbl, fir_nos_pulse, sizeof ktbl),
                  "the kernel table holds the UNITY pulse between applies (the DF->NOS entry stays honest)");
        }
    }
    CHECK(chip[7] == 0x00 && (dcache[7] & 0xE0) == 0,
          "reg 7: the cave cleared the shape bits (the FIR-put body); the iir bits were preserved from the cache");

    printf("== the round-7 correction: the cave cset DOES restore raw-muted 16/17 ==\n");
    fake_test_write(16, 0xFF); fake_test_write(17, 0xFF);
    fake_df_cset(9 + iir_state());               /* the same cset the fallback script ends with */
    CHECK(chip[16] == 0x30 && chip[17] == 0x2A,
          "the cave restore reaches ALL EIGHT volume regs (the device round-7 probe + the completed 0x8034b96c decode)");
    CHECK(chip[20] == 0x30 && chip[21] == 0x2A, "the same cset restores 20-23 as before");
    /* Corrected in place (§29.13): the round-5 model asserted the opposite
     * and the wall stayed green while the device disagreed - the shared-
     * assumption trap again.  The flashed 206's stuck silence was the
     * §29.10 scrambled emit (the garbage filter), cleared at the track
     * change by the stream-start filter re-assert (stub 3), not the volume
     * registers.  This flip is why the fallback script may now mute all
     * eight regs - restored by this very cset. */

    printf("== the fallback: no /dev/mem -> the script route, mute-all-8 ==\n");
    unlink(FIR_KMEM_PATH);                       /* force the fallback */
    memset(fake_ram, 0, sizeof fake_ram);
    fir_apply(2);
    CHECK(chip[37] == 0x05, "the fallback script engages");
    CHECK(fake_ram_is(2), "the fallback uploaded the personality's words");
    CHECK(chip[16] == 0x30 && chip[17] == 0x2A && chip[20] == 0x30 && chip[21] == 0x2A,
          "the fallback's closing cset restores the raw-muted 16/17 too (all eight regs)");
    CHECK(file_contains(MODDIR "/fir.sh", "echo \"16 0xFF\" > $T") &&
          file_contains(MODDIR "/fir.sh", "echo \"19 0xFF\" > $T"),
          "the fallback script mutes all eight (spot-checked 16/19)");
    CHECK(access(FIR_KMEM_PATH, F_OK) != 0, "the fallback never touched the kmem route");
    kmem_recreate();               /* back to the primary route for the scenarios below */

    printf("== the Standard pick through the same script (muted disengage) ==\n");
    fir_apply(0);
    CHECK(chip[37] == 0x00, "Standard: reg 37 disengaged inside the mute window");
    CHECK(chip[20] == 0x30 && chip[21] == 0x2A, "Standard: volumes restored");

    printf("== the raw rows: the reg-13 pattern + the reg-7 merge cave ==\n");
    chip[13] = dcache[13] = 0;
    /* the stock shape baseline: the cave-route scenarios above end with the
     * shape bits CLEARED (FIR_EN(1) - the correct 206r4 end state), so
     * re-assert the DF row's stock shape 2 like a real shape put does */
    dcache[7] = chip[7] = 0x40;
    reg13_apply();
    fake_drain_testnode();
    CHECK(chip[13] == 0xC0, "reg13: the 206r3 absent-state defaults (jit/dith/thd all off) = 0xC0, the stock value");
    write_state("dith", "1");
    reg13_apply();
    fake_drain_testnode();
    CHECK(chip[13] == 0x40, "reg13: dither on clears bit 7 (jit stays off - the 206r3 stock default)");
    unlink(MODDIR "/dith");
    write_state("iir", "2");
    iir_apply(2);
    fake_drain_testnode();
    CHECK((dcache[7] & 0x06) == (2 << 1), "the merge cave folds ONLY the iir bits into the cache");
    CHECK((dcache[7] & 0xE0) == 0x40, "the merge cave keeps the cache's shape bits");
    CHECK(chip[7] == dcache[7], "reg 7 written from the merged cache");
    unlink(MODDIR "/iir");

    printf("== rails down: the pick PARKS (the VER-56 amendment, report §35.2) ==\n");
    fake_rails = 0;
    chip[37] = 0x00;
    unsigned long long w = n_i2c_writes;
    fir_apply(2);
    CHECK(chip[37] == 0x00, "the NACK window: the cave's engage never lands");
    CHECK(n_i2c_writes == w, "nothing landed on the chip at all (the park fired no writes)");
    /* VER 56: a pick that cannot even reach the chip is no longer LOST
     * (VER 53 rolled the state file back and the user re-picked during
     * playback - the round's finding 1): it PARKS as the pending intent
     * - the row claims the pick, nothing burns, and the first audio edge
     * (or the next playing pick) applies it. */
    CHECK(firchar_state() == 2,
          "the rails-down pick PARKED - the row claims the pick (the pending marker of the saved-view rule)");
    CHECK(g_actx.pending && g_actx.requested.fir == 2 && g_actx.committed.fir == 0,
          "the parked pick is the pending intent (committed untouched: nothing was verified)");
    fake_rails = 1;
    fir_apply(2);                        /* playback starts: the edge (or this re-pick) applies it */
    CHECK(chip[37] == 0x05, "the parked pick engaged once the rails came up");
    CHECK(!g_actx.pending, "the parked intent resolved");
}

static void reapply_scenario(void)
{
    printf("== 207: the boot route (the reconciler's BOOT/EDGE legs over the real legacy route) ==\n");
    fake_chip_reset(0);                          /* boot: codec rails down */
    irq_fixture(100);
    CHECK(audio_irq_sum() > 0, "the fixture parses (pdma_desc + jz-asoc-aic lines)");
    firchar_write(3);                            /* Deep Soft pending at boot */
    dpsmod_actx_init();
    {
        struct audio_status bst;
        char bpath[256];
        int d33;
        audio_state_path(bpath, sizeof bpath);
        unlink(bpath);
        d33 = orig_get ? orig_get(33) : -1;
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "boot: the transitional import (the saved character pending)");
        CHECK(g_actx.pending && g_actx.requested.fir == 3,
              "boot: the saved character 3 is the PENDING intent (the chip powers on at Standard)");

        /* the converted loop reconciles only at audio edges: no edge yet,
         * nothing attempted on the chip (the boot-load's cold reg-37
         * readback is reads-only - it never writes the chip) */
        CHECK(n_i2c_tries == 0, "no audio edge yet: nothing was even attempted on the chip");

        /* a stale readback must never confirm: poison fir37 first */
        write_state("fir37", "es9038_i2c_read  index:37,data:0x5 (STALE LINE)");
        irq_fixture(120);                            /* the first stream starts */
        audio_reconcile(&g_actx, AUDIO_EDGE, &bst);
        CHECK(bst.code == AUDIO_PENDING && g_actx.pending && g_actx.retries == 1,
              "rails still down: the edge apply NACKs, verify fails - PENDING, budget consumed");
        CHECK(chip[37] == 0x00, "the engagement did not land");
        {
            char b[256] = {0};
            FILE *f = fopen(MODDIR "/fir37", "r");
            if (f) { size_t n = fread(b, 1, sizeof b - 1, f); (void)n; fclose(f); }
            CHECK(!strstr(b, "STALE"), "the stale fir37 line was overwritten by the fresh readback");
            CHECK(strstr(b, "error") || !b[0], "the fresh readback shows the NACK (no false confirm)");
        }

        fake_rails = 1;
        fake_set_ch1(0x30); fake_set_ch2(0x2A);
        irq_fixture(140);                            /* the next activity edge */
        audio_reconcile(&g_actx, AUDIO_EDGE, &bst);
        CHECK(bst.code == AUDIO_APPLIED && !g_actx.pending && g_actx.committed.fir == 3,
              "rails up: the edge apply + the reg-37 readback confirm");
        CHECK(chip[37] == 0x05, "reg 37 engaged");
        CHECK(chip[20] == 0x30 && chip[21] == 0x2A, "the apply restored the volumes");
        CHECK(fake_ram_is(3), "the apply uploaded the saved personality's words");
        CHECK(firchar_state() == 3, "the firchar state survives the boot apply");
        {
            unsigned long long tries0 = n_i2c_tries;
            audio_reconcile(&g_actx, AUDIO_EDGE, &bst);
            CHECK(bst.code == AUDIO_APPLIED && n_i2c_tries == tries0,
                  "no further edge: no re-apply (the reconcile is idempotent)");
        }
    }

    printf("== 207: a mid-wait pick supersedes the boot intent (the pick's own apply stands) ==\n");
    fake_chip_reset(1);
    fake_set_ch1(0x30); fake_set_ch2(0x2A);
    irq_fixture(200);
    firchar_write(3);                      /* the boot state: Deep Soft pending */
    {
        struct audio_status bst;
        char bpath[256];
        int d33;
        audio_state_path(bpath, sizeof bpath);
        unlink(bpath);
        dpsmod_actx_init();
        d33 = orig_get ? orig_get(33) : -1;
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "mid-wait: the boot intent captured (fir 3 pending)");
        firchar_write(5);                  /* the user picks ZOH in the menu mid-wait */
        fir_apply(5);                      /* the picker path - its OWN transaction */
        CHECK(g_actx.committed.fir == 5 && !g_actx.pending,
              "the pick's own transaction commits (the boot intent superseded)");
        CHECK(fake_ram_is(5), "the ADOPTED personality was uploaded (the pick's own apply)");
        CHECK(firchar_state() == 5, "the apply never rewrote the state file (the 206r2 pick-revert bug)");
        {
            unsigned long long writes0 = n_i2c_writes;
            irq_fixture(210);              /* the next audio edge */
            audio_reconcile(&g_actx, AUDIO_EDGE, &bst);
            CHECK(bst.code == AUDIO_APPLIED && n_i2c_writes == writes0,
                  "the edge after the pick re-applies NOTHING (the loop trusts the pick's verified commit)");
            CHECK(firchar_state() == 5, "the loop's character follows the pick (not the boot snapshot)");
        }
    }

    printf("== 207: a Digital Filter pick supersedes the boot intent (the DF-pick race) ==\n");
    fake_chip_reset(1);
    irq_fixture(300);
    firchar_write(3);                      /* boot: Deep Soft pending, rails not up yet */
    {
        struct audio_status bst;
        char bpath[256];
        int d33;
        audio_state_path(bpath, sizeof bpath);
        unlink(bpath);
        dpsmod_actx_init();
        d33 = orig_get ? orig_get(33) : -1;
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "DF race: the boot intent captured (fir 3 pending)");
        CHECK(g_actx.pending && g_actx.requested.fir == 3,
              "DF race: the boot machine is waiting on the rails for fir 3");
        dpsmod_request_df(2);              /* the Digital Filter pick - its OWN
                                            * transaction (the cset, the data33
                                            * write, the firchar -> Standard
                                            * coherence) */
        CHECK(g_actx.committed.fir == 0 && !g_actx.pending,
              "the DF pick committed: firchar -> Standard, the pending boot intent superseded");
        {
            unsigned long long writes0 = n_i2c_writes;
            unsigned long long tries0 = n_i2c_tries;
            irq_fixture(310);              /* playback starts: the edge the old loop applied at */
            audio_reconcile(&g_actx, AUDIO_EDGE, &bst);
            CHECK(bst.code == AUDIO_APPLIED && !g_actx.pending,
                  "the edge after the DF pick applies NOTHING (Standard cancelled the boot apply)");
            CHECK(n_i2c_writes == writes0 && n_i2c_tries == tries0,
                  "no upload happened at the edge (the stale boot character never applies)");
            CHECK(chip[37] == 0x00, "no personality engaged - the chip stays Standard");
        }
        CHECK(firchar_state() == 0, "the state stays Standard - chip, file and rows agree");
    }

    printf("== 207: a never-verifying session is BOUNDED (the reconciler budget) ==\n");
    fake_chip_reset(0);                    /* the rails never come up: every apply NACKs */
    irq_fixture(400);
    firchar_write(2);                      /* NOS Mild pending */
    {
        struct audio_status bst;
        char bpath[256];
        int d33, steps4 = 0;
        audio_state_path(bpath, sizeof bpath);
        unlink(bpath);
        dpsmod_actx_init();
        d33 = orig_get ? orig_get(33) : -1;
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "bounded: the boot intent captured (fir 2 pending)");
        while (steps4++ < 30) {            /* the 206r2 loop would spin for 24 h here */
            irq_fixture(400 + steps4 * 10);    /* an audio edge every second */
            audio_reconcile(&g_actx, AUDIO_EDGE, &bst);
            if (bst.code == AUDIO_GAVE_UP) break;
            CHECK(bst.code == AUDIO_PENDING, "the failed edges stay PENDING (the saved intent survives)");
        }
        CHECK(bst.code == AUDIO_GAVE_UP, "the never-verifying session ends (the budget is bounded)");
        CHECK(g_actx.retries == 0 && !g_actx.pending,
              "exactly AUDIO_RETRY_MAX unverified applies, then the give-up (not 24 h)");
        CHECK(steps4 <= AUDIO_RETRY_MAX, "the loop gave up after the budget, not 24 h");
        /* VER 53: the give-up no longer leaves the
         * row claiming a character the chip never played - the reconcile
         * persists the VERIFIED state and the state drops back to Standard
         * (a later pick applies normally; the 206r3 give-up kept the state
         * file at the unverified character). */
        CHECK(firchar_state() == 0, "the give-up drops the state back to Standard (the row claims what plays)");
        CHECK(g_actx.committed.fir == 0, "the committed view never claimed the unverified character");
    }
    firchar_write(0);                      /* leave the state clean */
    fake_rails = 1;                        /* 206r3: this scenario used to end rails-down and NACK every later chip write */

    printf("== malformed state files clamp (no OOB label reads) ==\n");
    write_state("firchar", "abc");
    CHECK(firchar_state() == 0, "garbage firchar clamps to Standard");
    write_state("firchar", "999");
    CHECK(firchar_state() == 0, "out-of-range firchar clamps");
    write_state("firchar", "-5");
    CHECK(firchar_state() == 0, "negative firchar clamps");
    CHECK(row_label(14) == firchar_row_lbl[0], "row 14's label safe with a garbage state");
    unlink(MODDIR "/firchar");
    write_state("dpll", "999");
    CHECK(row_label(10) == dpll_row_lbl[0], "out-of-range dpll clamps to the stock default 15");
    unlink(MODDIR "/dpll");
    write_state("iir", "42");
    CHECK(row_label(9) == iir_lbl[1], "out-of-range iir clamps to the stock default 50");
    unlink(MODDIR "/iir");
}

static void picker_edge_scenario(void)
{
    printf("== the FIR picker edges: wrap, cancel, double-ENTER, repeat dispatch ==\n");
    irq_fixture(100);                            /* keep unrelated paths quiet */
    firchar_write(0);
    firchar_picker_case_worker();                /* open */
    CHECK(picker_active == 1, "opened");
    firchar_picker_case_worker();                /* repeat dispatch while open */
    CHECK(picker_active == 1, "repeat dispatch ignored (no reopen)");

    *(int *)((char *)tr_lv + 0x74) = 6;          /* the last entry */
    fw_next_key(tr_lv);
    CHECK(*(int *)((char *)tr_lv + 0x74) == 0, "NEXT wraps 6 -> 0");
    fw_prev_key(tr_lv);
    CHECK(*(int *)((char *)tr_lv + 0x74) == 6, "PREV wraps 0 -> 6");

    struct ev er = { 0, 2, 32 };
    CHECK(picker_tail(tr_lv, (int)(intptr_t)&er) == 1, "RETURN handled");
    CHECK(picker_active == 0, "RETURN cancels: the picker closed");
    CHECK(firchar_state() == 0, "cancel left the state untouched");
    CHECK(*(tr_vmethod_t *)((char *)tr_poked_adapter + 0x30) == (tr_vmethod_t)tr_wrap_cnt,
          "cancel also restores the adapter slots");

    /* rapid double-ENTER: the opening swallow, then the real pick, then a
     * stray third release must not re-apply (pk is dead after close) */
    firchar_picker_case_worker();
    struct ev e16 = { 0, 2, 16 };
    CHECK(picker_tail(tr_lv, (int)(intptr_t)&e16) == 1 && picker_active == 1,
          "the opening ENTER-release swallowed");
    *(int *)((char *)tr_lv + 0x74) = 1;          /* NOS Pulse */
    CHECK(picker_tail(tr_lv, (int)(intptr_t)&e16) == 1, "the real pick handled");
    CHECK(picker_active == 0, "closed after the pick");
    CHECK(firchar_state() == 1, "the pick landed in the state file");
    CHECK(chip[37] == 0x05, "the pick engaged the fake chip");
    CHECK(fake_ram_is(1), "the pick uploaded NOS Pulse's 128+16 words");
    firchar_write(0);

    /* repeated open/close cycles: no state leaks */
    for (int i = 0; i < 3; i++) {
        firchar_picker_case_worker();
        CHECK(picker_active == 1, "reopen %d", i);
        CHECK(picker_tail(tr_lv, (int)(intptr_t)&er) == 1, "cancel %d", i);
        CHECK(picker_active == 0, "closed %d", i);
    }
    CHECK(firchar_state() == 0, "three open/cancel cycles changed nothing");
}

static void failures_scenario(void)
{
    printf("== graceful failure paths ==\n");
    /* the scale dialog's image-load bail (explicitly handled in the mod) */
    scale_active = 0;
    n_img_loads = n_img_unloads = 0;      /* VER 53: the leak gate */
    stub_fail_images = 1;
    CHECK(scale_open(9) == 0, "image load failure: open refused");
    CHECK(scale_active == 0, "no half-open scale dialog");
    CHECK(n_img_loads == 0, "no image was created for a failed load");
    stub_fail_images = 0;
    scale_active = 0;
    usleep(500 * 1000);                 /* VER 53: past scale_open's 400 ms parallel-path debounce */
    /* VER 53: the dialog-create failure path
     * leaked all three bitmaps in VER 51 - force it and count handles. */
    stub_fail_dlg_create = 1;
    n_img_loads = n_img_unloads = 0;
    CHECK(scale_open(10) == 0, "dialog-create failure: open refused");
    CHECK(n_img_loads == 3 && n_img_unloads == 3,
          "dialog-create failure: all three loaded bitmaps unloaded (the VER 51 leak)");
    stub_fail_dlg_create = 0;
    scale_active = 0;

    /* invalid data 33: the label hook must not substitute (no OOB) */
    orig_tv = cap_tv; orig_get = cap_get_oob;    /* data 33 = 99, out of range */
    pending = 1;
    const uint16_t orig_txt[4] = { u'S', u'h', u'p', 0 };
    cap_text = 0;
    my_tv((void *)0x1234, 8, orig_txt, 1);
    CHECK(cap_text == orig_txt, "out-of-range data 33: the stock label passes through");
    orig_tv = NULL; orig_get = NULL;

    /* read-only state dir: BOTH apply routes dead -> the apply aborts
     * BEFORE the chip is touched (firchar is written first, by design - the
     * state must survive a failed apply so the boot reapply retries it).
     * 206r4: the kmem seam file is deleted too - an EXISTING file stays
     * writable inside a 0555 dir (only creation/unlink is blocked), and
     * /dev/mem on the device is likewise always openable; the abort needs
     * both the kernel-table route and the script fallback to fail. */
    firchar_write(2);
    unlink(MODDIR "/fir.sh");                    /* 'w' on an existing file would
                                                    still succeed under 0555 */
    unlink(FIR_KMEM_PATH);                       /* no route but the script */
    chmod(MODDIR, 0555);
    unsigned long long w0 = n_i2c_writes;
    fir_apply(2);
    CHECK(n_i2c_writes == w0, "the apply aborted before any chip write");
    CHECK(access(MODDIR "/fir.sh", F_OK) != 0, "no script was left behind");
    CHECK(firchar_state() == 2, "the state file still holds the pending pick");
    chmod(MODDIR, 0755);
    firchar_write(0);

    /* hd_step: the reel math (forward, reverse, quantized to loaded frames).
     * The deltas are set explicitly so the assertions hold regardless of how
     * long the surrounding logging takes; ms-resolution jitter stays inside
     * each frame's window (>=10 ms margins). */
    hd_ok = 1;
    for (int i = 0; i < HD_N; i++) hd_img[i] = (void *)(uintptr_t)(0x10000 + i);
    hd_fps = 60; hd_skip = 1; hd_last_ms = 0; hd_phase = 0; hd_last_f = -1; hd_last_p = 0;
    uint8_t plane[0x2000] = {0};
    hd_last_ms = now_ms();
    void *r = hd_step(plane, 1);
    CHECK(r == hd_img[0], "first tick (dt=0): frame 0");
    CHECK(*(int *)(plane + PL_IDX) == 0, "PL_IDX = the nearest stock frame (0)");
    hd_last_ms = now_ms() - 50;
    r = hd_step(plane, 1);
    CHECK(r == hd_img[3], "50 ms forward at 60 fps: frame 3");
    hd_last_ms = now_ms() - 90;
    r = hd_step(plane, 2);
    CHECK(r == hd_img[57], "rewind 90 ms: backwards across the wrap to frame 57");
    CHECK(*(int *)(plane + PL_IDX) == 15, "PL_IDX = 57*16/60 = 15");
    hd_last_ms = now_ms();
    CHECK(hd_step(plane, 1) == NULL, "an unchanged frame returns NULL (no redraw)");

    /* the fps file: valid values quantize, invalid keeps the current value */
    write_state("fps", "30");
    anim_init();
    CHECK(hd_fps == 30 && hd_skip == 2, "fps 30: every other frame (hd_skip 2)");
    write_state("fps", "37");
    anim_init();
    CHECK(hd_fps == 30, "fps 37 (not a divisor of 60) rejected - 30 holds");
    write_state("fps", "60");
    anim_init();
    CHECK(hd_fps == 60 && hd_skip == 1, "fps 60: every frame");
    unlink(MODDIR "/fps");

    /* 207 (report §33.6), THE production bounded-chunk reel loader since
     * the pair flip (no 60-frame synchronous decode inside one UI tick,
     * and NO leak on a mid-load failure).  hd_ok: 0 = loading (stock
     * served), 1 = HD, -1 = failed permanently. */
    {
        uint8_t plane2[0x2000] = {0};
        for (int i = 0; i < 16; i++)          /* the stock 16 handles the stock path returns */
            *(void **)(plane2 + PL_IMG + 4 * i) = (void *)(uintptr_t)(0x2000 + i);

        /* A. chunked success: every tick loads at most HD_CHUNK frames and
         * serves the STOCK animation until the last chunk lands */
        hd_ok = 0; hd_next = 0; hd_base[0] = 0; memset(hd_img, 0, sizeof hd_img);
        hd_phase = 0; hd_last_f = -1; hd_last_p = 0; hd_last_ms = now_ms();
        n_img_loads = n_img_unloads = n_img_attempts = 0;
        int chunks = 0, ready_at = -1;
        void *ready_ret = NULL;
        for (int tick = 0; tick < 40; tick++) {
            unsigned before = n_img_loads;
            void *rr = hd_step(plane2, 1);
            unsigned d = n_img_loads - before;
            CHECK(d <= 4, "tick %d: at most 4 frames decoded in one tick", tick);
            if (hd_ok != 1) {
                CHECK(rr == (void *)(uintptr_t)(0x2000 + *(int *)(plane2 + PL_IDX)),
                      "tick %d: the stock handle is served while loading", tick);
            }
            chunks++;
            if (hd_ok == 1) { ready_at = chunks; ready_ret = rr; break; }
        }
        CHECK(ready_at == 15, "the 60 frames load in 15 bounded chunks (got ready at %d)", ready_at);
        CHECK(n_img_loads == 60 && n_img_unloads == 0, "60 loads total, nothing unloaded (no leak gate trips)");
        CHECK(ready_ret == hd_img[0],
              "the chunk-COMPLETING tick already serves the loaded frame 0 (dt=0: no phase jump)");
        CHECK(hd_step(plane2, 1) == NULL,
              "the immediate next tick is unchanged: NULL, no redraw");

        /* B. mid-load failure: everything loaded so far is UNLOADED (the
         * 206 defect leaked all decoded frames), and the stock animation
         * keeps working forever after */
        hd_ok = 0; hd_next = 0; hd_base[0] = 0; memset(hd_img, 0, sizeof hd_img);
        n_img_loads = n_img_unloads = n_img_attempts = 0;
        stub_fail_img_at = 6;                 /* attempts 0..5 succeed, the 6th fails */
        for (int tick = 0; tick < 5 && hd_ok == 0; tick++) hd_step(plane2, 1);
        CHECK(hd_ok == -1, "the 6th load attempt fails the reel permanently");
        CHECK(n_img_loads == 6, "exactly 6 frames had loaded (got %u)", n_img_loads);
        CHECK(n_img_unloads == 6, "all 6 decoded frames UNLOADED on the partial failure (no leak)");
        for (int i = 0; i < HD_N; i++) CHECK(hd_img[i] == NULL, "hd_img[%d] cleared", i);
        unsigned loads_after = n_img_loads, unloads_after = n_img_unloads;
        hd_last_ms = now_ms();
        CHECK(hd_step(plane2, 1) == (void *)(uintptr_t)(0x2000 + *(int *)(plane2 + PL_IDX)),
              "after the failure the stock animation serves");
        CHECK(n_img_loads == loads_after && n_img_unloads == unloads_after,
              "no further load/unload attempts after the permanent failure");
        stub_fail_img_at = -1;

        /* C. a bad resource path fails immediately, stock forever */
        hd_ok = 0; hd_next = 0; hd_base[0] = 0; memset(hd_img, 0, sizeof hd_img);
        n_img_loads = n_img_unloads = n_img_attempts = 0;
        stub_bad_res_str = 1;
        CHECK(hd_step(plane2, 1) != NULL && n_img_loads == 0 && hd_ok == -1,
              "an unresolvable resource path: no loads, permanent stock");
        stub_bad_res_str = 0;
    }

    /* the keymap parser: names, none, raw codes, junk lines.  "return = back"
     * is the identity: km_parse skips it (from == to), km_map stays 0. */
    int n = km_parse("enter = power\nprev = none\nnext = 35\nwhat is this\nreturn = back\n");
    CHECK(km_map[KEY_ENTER] == KEY_POWER, "enter -> power");
    CHECK(km_map[KEY_UP] == -1, "prev -> none (disabled)");
    CHECK(km_map[KEY_DOWN] == 35, "next -> raw code 35");
    CHECK(km_map[KEY_BACK] == 0, "return = back is the identity: no entry");
    CHECK(n == 3, "3 entries parsed (the identity and the junk line ignored)");
    /* 207: the lockout refusal - keymapd refuses
     * a map that disables BOTH enter and return at load time, and the
     * FALLBACK must refuse it too: a daemon death must never be able to
     * hand the player the very map the daemon rejected.  The refused
     * text never touches km_map (staging + commit-on-acceptance). */
    CHECK(km_parse("enter = none\nreturn = none\n") == -1,
          "a map disabling BOTH enter and return is REFUSED whole");
    CHECK(km_map[KEY_ENTER] == KEY_POWER,
          "the refused map leaves the previous map active");
    memset(km_map, 0, sizeof km_map);            /* leave the stock layout */
}

/* the raw backends for the keymap's interposed read()/close(): the km
 * statics are assigned directly (a static test binary has no dlsym chain),
 * and the wrappers must not recurse through libc's read/close */
static ssize_t km_raw_read(int fd, void *b, size_t n) { return syscall(SYS_read, fd, b, n); }
static int km_raw_close(int fd) { return syscall(SYS_close, fd); }

static void put_file(const char *path, const char *txt)
{
    FILE *f = fopen(path, "w");
    if (f) { fputs(txt, f); fclose(f); }
}

static void touch_file(const char *path)
{
    if (access(path, F_OK) != 0) {           /* utimensat alone never creates */
        int fd = open(path, O_CREAT | O_WRONLY, 0644);
        if (fd >= 0) close(fd);
        return;
    }
    utimensat(AT_FDCWD, path, NULL, 0);
}

static int file_eq(const char *path, const char *txt)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    static char b[4096];
    size_t n = fread(b, 1, sizeof b - 1, f);
    fclose(f);
    b[n] = 0;
    return n == strlen(txt) && !memcmp(b, txt, n);
}

/* ---- the keymap RUNTIME path (report §29.11) -----------------------------
 * The parser is covered above; this drives the REAL interposed read()
 * translation and the SD recheck state machine end to end:
 *   - input_event batches flow through the wrapper via a pre-seeded
 *     gpio-keys fd (the KM_TEST seam in km_is_keys - no char device exists
 *     under qemu), with raw backends assigned into the km statics (dlsym
 *     resolution is not in play in a static test binary);
 *   - km_refresh: card edges through the marker-file mount seam, the
 *     mtime+size dedup, the 2 s throttle, the stock reset when a mounted
 *     card has no keymap.txt (the internal copy unlinked too), the
 *     card-out persistence, and the card-less boot branch that loads the
 *     internal copy exactly once. */
static void km_scenario(void)
{
    printf("== the keymap runtime path (read() translation + the SD recheck) ==\n");

    const char *mark = MODDIR "/km_card.mounted";
    const char *sd   = KM_SD;
    const char *kc   = KM_INT;

    /* scratch reset (also clears any leftovers from earlier runs) */
    unlink(mark); unlink(sd); unlink(kc); unlink(MODDIR "/km_events");
    memset(km_map, 0, sizeof km_map);
    km_n = 0; km_src = -1; km_sd_mtime = -1; km_sd_size = -1;
    memset(km_fd, 0, sizeof km_fd);
    tr_enter_down = 0;
    setenv("KM_TEST_SD_FILE", mark, 1);

    /* ---- 1. translation through the interposed read() ------------------ */
    km_on = 1;
    real_read = km_raw_read;                  /* the km statics live in this TU */
    real_close = km_raw_close;
    CHECK(km_parse("enter = power\nprev = none\nnext = 35\nmenu = enter\n") == 4,
          "km_parse: 4 entries for the translation test");

    struct input_event ev[8];
    memset(ev, 0, sizeof ev);
    ev[0].type = EV_KEY; ev[0].code = KEY_ENTER; ev[0].value = 1;   /* -> power */
    ev[1].type = EV_KEY; ev[1].code = KEY_UP;    ev[1].value = 1;   /* -> none */
    ev[2].type = EV_KEY; ev[2].code = KEY_DOWN;  ev[2].value = 1;   /* -> 35 */
    ev[3].type = EV_KEY; ev[3].code = KEY_MENU;  ev[3].value = 1;   /* -> enter */
    ev[4].type = EV_KEY; ev[4].code = KEY_MENU;  ev[4].value = 0;   /* release */
    FILE *f = fopen(MODDIR "/km_events", "wb");
    CHECK(f, "km_events fixture open");
    fwrite(ev, sizeof ev, 1, f);
    fclose(f);

    int fd = open(MODDIR "/km_events", O_RDONLY);
    CHECK(fd >= 0, "km_events open");
    km_fd[fd] = 1;                            /* the KM_TEST seam: pretend gpio-keys */
    ssize_t r = read(fd, ev, sizeof ev[0] * 4);
    CHECK(r == (ssize_t)(sizeof ev[0] * 4), "read() returns the full batch");
    CHECK(ev[0].type == EV_KEY && ev[0].code == KEY_POWER, "enter -> power through read()");
    CHECK(ev[1].type == EV_SYN && ev[1].code == SYN_REPORT && ev[1].value == 0,
          "prev -> none is neutralized to EV_SYN/SYN_REPORT (not dropped)");
    CHECK(ev[2].type == EV_KEY && ev[2].code == 35, "next -> raw code 35");
    CHECK(ev[3].type == EV_KEY && ev[3].code == KEY_ENTER && ev[3].value == 1,
          "menu -> enter");
    CHECK(tr_enter_down == 1, "the app-facing ENTER flag set by the mapped press");
    /* the first read() also ran km_refresh(0): no card, no saved keymap -
     * the source flips to 2 (internal-copy branch already taken) and the
     * map survives */
    CHECK(km_src == 2, "the card-less refresh ran once through read()");
    CHECK(km_map[KEY_ENTER] == KEY_POWER, "the map survived the card-less refresh");

    r = read(fd, ev, sizeof ev[0] * 1);
    CHECK(r == (ssize_t)sizeof ev[0] && ev[0].code == KEY_ENTER && ev[0].value == 0,
          "the release flows through translated");
    CHECK(tr_enter_down == 0, "the release clears the app-facing ENTER flag");
    close(fd);
    CHECK(km_fd[fd] == 0, "the interposed close() invalidates the fd cache");

    /* the fast path: a known non-input fd passes through untouched */
    int fd2 = open(MODDIR "/km_events", O_RDONLY);
    km_fd[fd2] = -1;
    lseek(fd2, 3 * (long)sizeof ev[0], SEEK_SET);      /* re-read the menu press */
    r = read(fd2, ev, sizeof ev[0]);
    CHECK(r == (ssize_t)sizeof ev[0] && ev[0].code == KEY_MENU && ev[0].value == 1,
          "the fast path leaves a known non-input fd untranslated");
    close(fd2);

    /* ---- 2. the SD recheck state machine -------------------------------- */
    km_on = 0;
    put_file(sd, "enter = menu\n");
    touch_file(mark);
    km_src = -1;                              /* fresh boot state */
    km_refresh(1);
    CHECK(km_map[KEY_ENTER] == KEY_MENU && km_n == 1 && km_src == 1,
          "card in + keymap.txt: the SD map loads (src 1)");
    CHECK(file_eq(kc, "enter = menu\n"), "the internal copy is written for card-less boots");

    /* the mtime+size dedup: changed content but identical stats -> no reload
     * ("power = down\n" is the same 13 bytes as "enter = menu\n") */
    struct stat st;
    CHECK(stat(sd, &st) == 0, "stat the SD keymap");
    put_file(sd, "power = down\n");           /* same size, different mapping */
    struct timespec ts[2] = { st.st_atim, st.st_mtim };
    utimensat(AT_FDCWD, sd, ts, 0);           /* restore the original mtime */
    km_last.tv_sec -= 3;
    km_refresh(0);
    CHECK(km_map[KEY_ENTER] == KEY_MENU && km_map[KEY_DOWN] == 0,
          "the dedup holds: identical mtime+size is not re-read");

    /* a bumped mtime -> the whole map reloads (km_parse resets first).
     * The bump is EXPLICIT (old + 10 s): the whole scenario runs inside
     * one wall-clock second, so a touch-to-now would land on the same
     * time_t the dedup compares. */
    { struct timespec tb[2] = { st.st_atim, st.st_mtim };
      tb[1].tv_sec += 10;
      utimensat(AT_FDCWD, sd, tb, 0); }
    km_last.tv_sec -= 3;
    km_refresh(0);
    CHECK(km_map[KEY_POWER] == KEY_DOWN && km_map[KEY_ENTER] == 0,
          "a bumped mtime reloads the whole map");

    /* a mounted card WITHOUT keymap.txt -> stock reset + copy removed */
    unlink(sd);
    km_refresh(1);
    CHECK(km_n == 0 && km_src == 0 && km_map[KEY_DOWN] == 0,
          "card in, keymap gone: the stock layout is restored (src 0)");
    CHECK(access(kc, F_OK) != 0, "the reset also removes the internal copy");

    /* card out: the loaded map persists (no revert) */
    put_file(sd, "power = menu\n");
    km_refresh(1);
    CHECK(km_map[KEY_POWER] == KEY_MENU && km_src == 1, "re-map from the SD file");
    unlink(mark);
    km_last.tv_sec -= 3;
    km_refresh(0);
    CHECK(km_map[KEY_POWER] == KEY_MENU && km_src == 1,
          "card out does NOT revert the mapping (the SD map persists)");

    /* no card at boot: the internal copy loads exactly once (src 2) */
    km_src = -1;
    km_refresh(1);
    CHECK(km_map[KEY_POWER] == KEY_MENU && km_src == 2,
          "no card: the internal copy loads (src 2)");
    unlink(kc);
    km_last.tv_sec -= 3;
    km_refresh(0);
    CHECK(km_map[KEY_POWER] == KEY_MENU,
          "with no card the internal branch never re-runs");

    /* the 2 s throttle: a fresh SD file within the window is ignored.
     * The mtime is bumped EXPLICITLY: the scenario runs inside one
     * wall-clock second, so the new file would otherwise land on the same
     * mtime+size the last SD read latched - and the 207 dedup
     * (mtime+size, no src condition) would rightly swallow it. */
    put_file(sd, "enter = back\n");
    touch_file(mark);
    { struct stat stt; CHECK(stat(sd, &stt) == 0, "stat the throttle file");
      struct timespec tbt[2] = { stt.st_atim, stt.st_mtim };
      tbt[1].tv_sec += 100;
      utimensat(AT_FDCWD, sd, tbt, 0); }
    km_refresh(0);                            /* < 2 s since the last refresh */
    CHECK(km_map[KEY_POWER] == KEY_MENU && km_map[KEY_ENTER] == 0,
          "the 2 s throttle swallows an immediate recheck");
    km_last.tv_sec -= 3;
    km_refresh(0);
    CHECK(km_map[KEY_ENTER] == KEY_BACK,
          "after the window the recheck picks the file up");

    /* ---- 3. the lockout refusal through the SD recheck --
     * the refused SD file keeps the LIVE map untouched and the internal
     * copy is never written from a refused text; the refused file is a
     * dedup hit (mtime+size latched before the parse) until it changes. */
    put_file(sd, "enter = none\nreturn = none\n");
    km_last.tv_sec -= 3;
    km_refresh(0);
    CHECK(km_map[KEY_ENTER] == KEY_BACK && km_src == 1,
          "the refused SD map keeps the previous map active (the daemon's rule, now the fallback's)");
    CHECK(file_eq(kc, "enter = back\n"),
          "the internal copy still holds the last ACCEPTED map (never written from a refused text)");
    km_last.tv_sec -= 3;
    km_refresh(0);                              /* unchanged file: a dedup hit */
    CHECK(km_map[KEY_ENTER] == KEY_BACK,
          "the unchanged refused file does not disturb the live map");

    /* cleanup: leave the stock layout */
    unlink(mark); unlink(sd); unlink(kc); unlink(MODDIR "/km_events");
    memset(km_map, 0, sizeof km_map);
    km_n = 0; km_src = -1; km_sd_mtime = -1; km_sd_size = -1;
    km_on = 0;
    tr_enter_down = 0;
}

/* ---- the keymap DAEMON passivity seam (the 207 pair flip, report §33.6) ----
 * keymapd owns the pipeline when alive: it translates the REAL gpio-keys
 * stream and feeds the player its virtual device (the magic input_id).
 * The hook must NOT translate that stream a second time.  Two guards:
 * the per-fd magic id (km_fd == 2) and the LIVE-HELD marker flock
 * (km_daemon).  Passive = no TRANSLATION; the ENTER-state tracking
 * (tr_enter_down, the LV +0x8c gate) stays live on the virtual stream -
 * it IS the app-facing one. */
static void km_daemon_seam_scenario(void)
{
    printf("== the keymap passivity seam (the virtual fd + the daemon flock) ==\n");
    const char *marker = MODDIR "/keymapd.on";
    unlink(marker);

    km_on = 1;
    km_daemon = 0;
    real_read = km_raw_read;
    real_close = km_raw_close;
    CHECK(km_parse("enter = power\n") == 1, "the seam scenario's map: enter -> power");
    CHECK(km_map[KEY_ENTER] == KEY_POWER, "the map is live");

    struct input_event ev[2];
    memset(ev, 0, sizeof ev);
    ev[0].type = EV_KEY; ev[0].code = KEY_ENTER; ev[0].value = 1;
    ev[1].type = EV_KEY; ev[1].code = KEY_ENTER; ev[1].value = 0;
    put_file(MODDIR "/km_events", "");
    FILE *f = fopen(MODDIR "/km_events", "wb");
    fwrite(ev, sizeof ev, 1, f);
    fclose(f);

    /* ---- A. the virtual fd (the magic input_id): passive --------------- */
    int fd = open(MODDIR "/km_events", O_RDONLY);
    CHECK(fd >= 0, "the virtual-fd fixture opens");
    km_fd[fd] = 2;                       /* the KM_TEST seam: keymapd's virtual fd */
    ssize_t r = read(fd, ev, sizeof ev[0] * 2);
    CHECK(r == (ssize_t)(sizeof ev[0] * 2), "the virtual stream read");
    CHECK(ev[0].type == EV_KEY && ev[0].code == KEY_ENTER,
          "the virtual fd is NOT translated (the daemon already did: enter stays enter)");
    CHECK(ev[1].type == EV_KEY && ev[1].code == KEY_ENTER,
          "the virtual release stays untranslated");
    CHECK(tr_enter_down == 0, "the ENTER tracking stayed LIVE on the virtual release");
    close(fd);

    /* ---- B. the marker flock: a live daemon means a passive hook ------ */
    int mfd = open(marker, O_CREAT | O_RDWR, 0644);
    CHECK(mfd >= 0, "the marker opens");
    CHECK(flock(mfd, LOCK_EX | LOCK_NB) == 0, "the test takes the daemon's lock");
    km_last.tv_sec -= 3;
    km_refresh(0);                       /* the 2 s window ages out; the probe runs */
    CHECK(km_daemon == 1, "the held flock is probed: the daemon is alive");
    fd = open(MODDIR "/km_events", O_RDONLY);
    km_fd[fd] = 1;                       /* even a REAL-classified fd stays passive */
    lseek(fd, 0, SEEK_SET);
    read(fd, ev, sizeof ev[0] * 2);
    CHECK(ev[0].code == KEY_ENTER,
          "a live daemon: the hook does not translate even the real fd (belt to the id's braces)");
    CHECK(tr_enter_down == 0, "the ENTER tracking stays live in the live-daemon state");

    /* ---- C. the daemon dies: the lock releases, the hook resumes ------- */
    CHECK(flock(mfd, LOCK_UN) == 0, "the test releases the lock (the daemon died)");
    /* the stale file remains - the probe must acquire AND drop the lock */
    CHECK(access(marker, F_OK) == 0, "the stale marker shell remains (the crash case)");
    km_last.tv_sec -= 3;
    km_refresh(0);
    CHECK(km_daemon == 0, "the stale (unheld) marker means NO daemon: the hook is active");
    lseek(fd, 0, SEEK_SET);
    read(fd, ev, sizeof ev[0] * 2);
    CHECK(ev[0].type == EV_KEY && ev[0].code == KEY_POWER,
          "the daemon gone: the hook translates again (enter -> power)");
    CHECK(tr_enter_down == 0, "the translated release clears the ENTER flag");

    /* ---- D. the absent-marker fast case -------------------------------- */
    close(mfd);
    unlink(marker);
    km_last.tv_sec -= 3;
    km_refresh(0);
    CHECK(km_daemon == 0, "no marker at all: active (the common daemon-less case)");
    close(fd);
    unlink(MODDIR "/km_events");
    memset(km_map, 0, sizeof km_map);
    km_n = 0; km_src = -1;
    km_on = 0;
    tr_enter_down = 0;
}

static void scrobble_cmd_scenario(void)
{
    printf("== the scrobbler toggle: the emitted commands + external state ==\n");
    usleep(400 * 1000);                           /* clear the worker's debounce */
    write_state("scrobble", "1");                 /* an EXTERNAL state change */
    CHECK(row_label(15) == scrobble_lbl[1], "an external state change reflects in the label");
    unlink(MODDIR "/scrobble");
    CHECK(row_label(15) == scrobble_lbl[0], "and back");

    usleep(400 * 1000);
    unsigned unk0 = (unsigned)n_unknown_cmds;
    scrobble_case_worker();                       /* toggle On */
    CHECK(strstr(last_sh_cmd, "S93_scrobbled start"), "On emits S93 start");
    CHECK((unsigned)n_unknown_cmds == unk0 + 1, "the S93 verb is the one unknown command");
    usleep(400 * 1000);
    scrobble_case_worker();                       /* toggle Off */
    CHECK(strstr(last_sh_cmd, "killall scrobbled"), "Off emits killall");
    CHECK(flag_state(MODDIR "/scrobble", 0) == 0, "Off: the state file is 0");
    CHECK((unsigned)n_unknown_cmds == unk0 + 1, "killall is a known no-op for the interpreter");

    printf("== dispatch bounds: routing, the scale guard, out-of-range ==\n");
    unlink(MOD13_JIT); unlink(MOD13_DITH); unlink(MOD13_THD); unlink(MODDIR "/iir");
    unlink(MODDIR "/scrobble");
    for (int row = 0; row <= 8; row++) row_enter_dispatch(row);   /* the stock rows */
    CHECK(flag_state(MOD13_JIT, 1) == 1 && flag_state(MOD13_DITH, 0) == 0 &&
          flag_state(MOD13_THD, 0) == 0 && flag_state(MODDIR "/scrobble", 0) == 0,
          "rows 0..8: no mod state changed");

    /* the guard: while a scale dialog owns the screen every row dispatch
     * is a no-op - the v12.0 double-fire lesson, held in one place */
    scale_active = 1;
    row_enter_dispatch(11); row_enter_dispatch(14); row_enter_dispatch(15);
    CHECK(flag_state(MOD13_JIT, 1) == 1 && picker_active == 0 &&
          flag_state(MODDIR "/scrobble", 0) == 0,
          "a scale dialog swallows rows 11/14/15 entirely");
    scale_active = 0;

    /* out-of-range: ignored, no crash */
    row_enter_dispatch(16); row_enter_dispatch(-1);
    CHECK(flag_state(MODDIR "/scrobble", 0) == 0, "out-of-range rows ignored");

    /* rows 11..13: the reg-13 cycle workers, each through its own row -
     * verified at the chip through the es9038_test drain */
    chip[13] = dcache[13] = 0;
    row_enter_dispatch(11);
    fake_drain_testnode();
    CHECK(chip[13] == 0xE0, "row 11: the first tap turns jit ON (absent = Off, the 206r3 stock default) = 0xE0");
    row_enter_dispatch(12);
    fake_drain_testnode();
    CHECK(chip[13] == 0x60, "row 12: dither on (bit 7 clear) = 0x60");
    row_enter_dispatch(13);
    fake_drain_testnode();
    CHECK(chip[13] == 0x20, "row 13: thd on (bit 6 clear) = 0x20");
    row_enter_dispatch(13);                       /* rapid repeat tap */
    CHECK(flag_state(MOD13_THD, 0) == 1, "the 300 ms debounce: one action per tap");
    unlink(MOD13_JIT); unlink(MOD13_DITH); unlink(MOD13_THD);

    /* row 9's fallback: images unavailable -> the IIR cycle worker */
    stub_fail_images = 1;
    usleep(450 * 1000);                           /* clear scale_open's 400 ms debounce */
    row_enter_dispatch(9);
    CHECK(iir_state() == 2, "row 9 fallback: the IIR cycle ran (50 -> 60, the 206r3 default)");
    CHECK((dcache[7] & 0x06) == (2 << 1), "the IIR cave folded 60 kHz into reg 7");

    /* row 10's fallback: the DPLL sub-list */
    row_enter_dispatch(10);
    CHECK(picker_active == 1 && pk == &dpll_inst, "row 10 fallback: the DPLL sub-list");
    {
        struct ev er = { 0, 2, 32 };
        CHECK(picker_tail(tr_lv, (int)(intptr_t)&er) == 1, "cancel the DPLL sub-list");
        CHECK(picker_active == 0, "closed");
    }
    stub_fail_images = 0;

    /* row 14: the FIR picker, and a repeat dispatch while open is ignored */
    usleep(450 * 1000);
    row_enter_dispatch(14);
    CHECK(picker_active == 1 && pk == &fir_inst, "row 14: the FIR picker");
    row_enter_dispatch(14);
    CHECK(picker_active == 1, "repeat dispatch while open: no reopen");
    {
        struct ev er = { 0, 2, 32 };
        CHECK(picker_tail(tr_lv, (int)(intptr_t)&er) == 1, "cancel the FIR picker");
        CHECK(picker_active == 0, "closed");
    }

    /* row 15: the toggle through the dispatch, debounced under a rapid
     * double tap (the parallel click paths all funnel into the worker) */
    usleep(450 * 1000);
    row_enter_dispatch(15);
    CHECK(flag_state(MODDIR "/scrobble", 0) == 1, "row 15: toggled On");
    row_enter_dispatch(15);
    CHECK(flag_state(MODDIR "/scrobble", 0) == 1, "rapid double tap: still one action");
    unlink(MODDIR "/scrobble");

    /* NEXT on the last row wraps to 0 and rescrolls to the top (fresh build) */
    void *lv = fw_build_screen();
    *(int *)((char *)lv + 0x74) = 15;
    fw_next_key(lv);
    CHECK(*(int *)((char *)lv + 0x74) == 0, "NEXT wraps 15 -> 0");
    CHECK(fw_first == 0, "the window rescrolled to the top");
}

/* ---------------- negative controls: verify/apply and the label matrix ------ */
static void negative_scenario(void)
{
    printf("== patch-anchor negative controls (verify-then-write) ==\n");
    /* scratch words in the mapped fake image area, far from every live patch */
    volatile uint32_t *s0 = (volatile uint32_t *)(uintptr_t)0x79f000;
    volatile uint32_t *s1 = (volatile uint32_t *)(uintptr_t)0x79f004;
    *s0 = 0x11111111u;
    *s1 = 0xAAAAAAAAu;
    struct patch bad = { 0x79f000, 0x22222222u, 0x33333333u };
    CHECK(verify(&bad, 1, "negative test") == -1,
          "verify refuses a word that does not match the expected stock value");
    CHECK(*s0 == 0x11111111u, "a failed verify writes nothing");
    bad.orig = 0x11111111u;
    CHECK(verify(&bad, 1, "negative test") == 0, "verify accepts the exact stock word");
    CHECK(apply(&bad, 1) == 0 && *s0 == 0x33333333u,
          "apply writes the replacement after verification passes");
    CHECK(verify(&bad, 1, "negative test") == -1,
          "verify rejects the already-patched word (a second apply is refused)");
    struct patch noop = { 0x79f004, 0xAAAAAAAAu, 0xAAAAAAAAu };
    CHECK(apply(&noop, 1) == 0 && *s1 == 0xAAAAAAAAu,
          "an identity patch is a no-op");
    CHECK(verify(patches, N(patches), "code patches") == -1,
          "the zeroed/non-V1.3 fake image makes verify refuse the stock patch table");
    CHECK(verify(hook_patches, N(hook_patches), "hooks") == -1,
          "the zeroed/non-V1.3 fake image makes verify refuse the hook patch table");
    mprotect((void *)(uintptr_t)0x79f000, 4096, PROT_READ | PROT_WRITE | PROT_EXEC);

    printf("== full row-1 label matrix (all 8 filter shapes + FIR NOS override) ==\n");
    static const uint16_t tv_stext[4] = { u'S', u'h', u'p', 0 };
    orig_tv = cap_tv; orig_get = cap_get;
    firchar_write(0);
    for (int v = 0; v < NFILT; v++) {
        cap_get_ret = v;
        pending = 1;
        cap_text = 0;
        my_tv((void *)0x1234, 8, tv_stext, 1);
        CHECK(cap_text && u16eq(cap_text, label_of[v]),
              "shape %d label substitutes the stock filter name", v);
    }
    firchar_write(1);                            /* NOS Pulse engaged */
    cap_get_ret = 6;                             /* even a Brickwall data-33 value */
    pending = 1;
    cap_text = 0;
    my_tv((void *)0x1234, 8, tv_stext, 1);
    CHECK(cap_text && u16eq(cap_text, u"NOS"),
          "FIR engaged: row 1 shows NOS regardless of the shape index");
    firchar_write(0);
    cap_get_ret = 2;
    orig_tv = NULL; orig_get = NULL;

    printf("== all 7 row-14 labels read the state file; invalid clamps ==\n");
    for (int i = 0; i < FIRCHARN; i++) {
        firchar_write(i);
        CHECK(row_label(14) == firchar_row_lbl[i], "row 14 label state %d", i);
    }
    firchar_write(0);
    CHECK(row_label(15) == scrobble_lbl[0], "row 15 default Off");
    write_state("scrobble", "1");
    CHECK(row_label(15) == scrobble_lbl[1], "row 15 state 1 On");
    unlink(MODDIR "/scrobble");
}

/* ---------------- build 206r4, VER 52 (report §29.13) ------------------------
 * The VER-52 fix set, each gated end to end against the fake chip:
 * the kernel-table transaction (identity preflight, partial-write repair,
 * the dead-route latch), the mid-tick pick winning over the stale boot
 * apply, Standard's saved-shape reconciliation (the issue-5 regression
 * the kernel-table route introduced), and the fresh-boot contract (the
 * boot assert vs the shipped kernels' A2l cache defaults). */
static void *tick_changer(void *arg)
{
    usleep(120 * 1000);                     /* land while the edge reconcile is in flight */
    fir_apply(0);                           /* Standard picked mid-window - its OWN
                                             * transaction through the reconciler */
    return arg;
}

/* VER 53's lock-window variant (tick_changer_locked) is GONE with the
 * conversion: the shipped window existed because the tick checked the
 * state BEFORE taking fir_mx while the pick wrote it under the lock -
 * the reconciler's single ctx->mx serializes the pick transaction and
 * the edge reconcile by construction, so the race cannot reappear.  The
 * scenario below keeps the deterministic invariant that window carried
 * (a committed pick is never resurrected) as its second leg. */

static void ver52_fixes_scenario(void)
{
    printf("== VER 52: the kernel-table transaction (identity preflight / partial write / dead route) ==\n");
    fake_chip_reset(1);
    fir_kmem_gate_clear();                 /* VER 54: model a fresh boot (the latch + its persisted file) */
    kmem_recreate();
    fake_set_ch1(0x30); fake_set_ch2(0x2A);

    /* (a) identity refusal: an unexpected kernel table is never written */
    {
        unsigned int junk[128];
        for (int i = 0; i < 128; i++) junk[i] = 0x600DF00Du + (unsigned)i;
        FILE *f = fopen(FIR_KMEM_PATH, "wb");
        if (f) { fseek(f, 0x41d5a4, SEEK_SET); fwrite(junk, 4, 128, f); fclose(f); }
        memset(fake_ram, 0, sizeof fake_ram);
        fir_apply(2);
        CHECK(chip[37] == 0x05, "identity-refused: the apply still engages via the script route");
        CHECK(fake_ram_is(2), "identity-refused: the script uploaded the personality");
        unsigned int tbl[128] = {0};
        FILE *kf = fopen(FIR_KMEM_PATH, "rb");
        CHECK(kf != NULL, "identity-refused: the kmem file survived");
        if (kf) {
            CHECK(fseek(kf, 0x41d5a4, SEEK_SET) == 0 && fread(tbl, 4, 128, kf) == 128,
                  "identity-refused: the table reads back");
            fclose(kf);
            CHECK(memcmp(tbl, junk, sizeof tbl) == 0,
                  "identity-refused: NOTHING was written into the unexpected table (the blind-write refusal)");
        }
    }

    /* (b) the partial write: 200 bytes of the personality land, the transfer
     * fails, the unity REPAIR succeeds -> no mixed table, route stays alive,
     * the script finishes the job.  VER 53: the seam's full-slice unity
     * compare makes this a REAL partial personality write now (VER 52's
     * 16-byte compare classified every personality as unity, so the knob
     * never sliced anything and this case tested a clean route apply) -
     * the regenerated fir.sh below is the proof the fallback ran. */
    kmem_recreate();
    km_test_fail_swap = 200;
    unlink(MODDIR "/fir.sh");
    memset(fake_ram, 0, sizeof fake_ram);
    fir_apply(3);
    CHECK(chip[37] == 0x05, "partial-write: the apply engages via the script fallback");
    CHECK(access(MODDIR "/fir.sh", F_OK) == 0,
          "partial-write: the SCRIPT route ran (fir.sh regenerated - the personality write really was sliced)");
    CHECK(fake_ram_is(3), "partial-write: the fallback uploaded the personality");
    {
        unsigned int tbl[128] = {0};
        FILE *kf = fopen(FIR_KMEM_PATH, "rb");
        CHECK(kf != NULL, "partial-write: the kmem file exists");
        if (kf) { fseek(kf, 0x41d5a4, SEEK_SET); fread(tbl, 4, 128, kf); fclose(kf); }
        CHECK(memcmp(tbl, fir_nos_pulse, sizeof tbl) == 0,
              "partial-write: the unity REPAIR landed (the next stock DF->NOS uploads a clean table)");
    }
    CHECK(fir_kmem_dead == 0, "partial-write: the repaired route is NOT dead");

    /* (c) the dead route: the repair fails too -> fir_kmem_dead latches.
     * VER 53: the latch is a persistent STATE - while the repair keeps
     * failing the route stays gated, and the first HEALTHY repair
     * attempt un-latches it (the self-heal). */
    kmem_recreate();
    km_test_fail_swap = 100;
    km_test_fail_repair = 1;
    memset(fake_ram, 0, sizeof fake_ram);
    fir_apply(4);
    CHECK(chip[37] == 0x05, "dead-route: the apply engages via the script");
    CHECK(fake_ram_is(4), "dead-route: the fallback uploaded the personality");
    CHECK(fir_kmem_dead == 1, "dead-route: the failed repair latched fir_kmem_dead");
    km_test_fail_swap = -1; km_test_fail_repair = 0;
    {
        /* a table holding one of OUR personalities would PASS an identity
         * check - only the dead latch can explain the script route here.
         * VER 53: re-arm the repair failure so the latch's own re-attempt
         * fails too -> the latch must hold across applies. */
        FILE *f = fopen(FIR_KMEM_PATH, "wb");
        if (f) { fseek(f, 0x41d5a4, SEEK_SET); fwrite(fir_tab_of[2], 4, 128, f); fclose(f); }
        km_test_fail_repair = 1;
        unlink(MODDIR "/fir.sh");
        memset(fake_ram, 0, sizeof fake_ram);
        fir_apply(5);
        CHECK(access(MODDIR "/fir.sh", F_OK) == 0,
              "dead-route: a later apply used the SCRIPT (fir.sh regenerated; the repair re-attempt failed, the latch held)");
        CHECK(fake_ram_is(5), "dead-route: the script uploaded the personality");
        CHECK(fir_kmem_dead == 1, "dead-route: the re-failing repair kept the latch");
        km_test_fail_repair = 0;
        /* VER 53: the self-heal - the first healthy repair un-latches the
         * route: the entry repair writes the unity pulse and READS IT
         * BACK, then the apply proceeds through the kernel-table route. */
        unlink(MODDIR "/fir.sh");
        memset(fake_ram, 0, sizeof fake_ram);
        fir_apply(6);
        CHECK(access(MODDIR "/fir.sh", F_OK) != 0,
              "self-heal: the repaired route carried the apply (no script was written)");
        CHECK(fir_kmem_dead == 0, "self-heal: the verified repair un-latched the route");
        CHECK(chip[37] == 0x05, "self-heal: the kernel-table route engaged");
        CHECK(fake_ram_is(6), "self-heal: the kernel cave uploaded personality 6");
    }
    fir_kmem_gate_clear();                 /* VER 54: model the next boot (memory-only state + the persisted file) */

    printf("== 207: a mid-window Standard pick wins (the tick's race on the reconciler) ==\n");
    fake_chip_reset(1);
    kmem_recreate();
    irq_fixture(100);
    firchar_write(3);                       /* the boot intent: Deep Soft pending */
    {
        struct audio_status bst;
        char bpath[256];
        int d33;
        audio_state_path(bpath, sizeof bpath);
        unlink(bpath);
        dpsmod_actx_init();
        d33 = orig_get ? orig_get(33) : -1;
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "mid-window race: the boot intent captured (fir 3 pending)");
        CHECK(g_actx.pending && g_actx.requested.fir == 3,
              "the boot machine is waiting on the rails for fir 3");
        irq_fixture(120);                   /* the audio edge */
        pthread_t th;
        pthread_create(&th, NULL, tick_changer, NULL);
        audio_reconcile(&g_actx, AUDIO_EDGE, &bst);   /* the edge the tick applied at */
        pthread_join(th, NULL);
        CHECK(chip[37] == 0x00,
              "the STALE boot personality never survives a mid-window Standard pick (either interleaving)");
        CHECK(firchar_state() == 0 && !g_actx.pending && g_actx.committed.fir == 0,
              "the verified Standard stands - chip, file, rows and the reconciler agree");
        /* the deterministic variant (the lock-window leg's invariant):
         * a pick that already committed before the edge is never
         * resurrected - the reconciler's single lock closed the
         * check-before-lock window by construction */
        firchar_write(3);
        unlink(bpath);   /* scenario hygiene: the recency re-import has 1 s
                           * mtime granularity and the harness writes faster
                           * than that; a real downgrade-era pick is another
                           * process lifetime and never races the commit */
        d33 = orig_get ? orig_get(33) : -1;
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "the boot intent re-armed (fir 3 pending)");
        CHECK(g_actx.pending, "the boot machine waits again");
        fir_apply(0);                       /* Standard picked - its own transaction */
        CHECK(!g_actx.pending && g_actx.committed.fir == 0,
              "the pick committed - the pending boot intent superseded");
        irq_fixture(160);                   /* the audio edge */
        audio_reconcile(&g_actx, AUDIO_EDGE, &bst);
        CHECK(bst.code == AUDIO_APPLIED && chip[37] == 0x00 && !g_actx.pending,
              "the edge after a committed pick re-applies NOTHING (no stale apply, no lock deadlock)");
        CHECK(firchar_state() == 0, "the state file stays Standard");
    }

    printf("== VER 52: Standard reconciles the SAVED Digital Filter shape (issue 5) ==\n");
    fake_chip_reset(1);
    kmem_recreate();
    fake_set_ch1(0x30); fake_set_ch2(0x2A);
    unlink(MODDIR "/iir");                  /* the absent-state IIR default = 50 kHz */
    orig_get = cap_get; cap_get_ret = 4;    /* the saved DF = Apodizing (mixer 4) */
    fir_apply(2);                           /* the kernel-table route: engages, shape 000 */
    CHECK(chip[37] == 0x05, "the personality engaged (reg37 = 5)");
    CHECK((dcache[7] & 0xE0) == 0, "the cave cleared the cache's shape bits (the issue-5 root cause)");
    fir_apply(0);                           /* Standard */
    CHECK(chip[37] == 0x00, "Standard disengaged the FIR");
    CHECK((chip[7] & 0xE0) == 0x80,
          "the chip holds the SAVED shape 4 (Apodizing), not Fast Linear - the reconciliation");
    CHECK((chip[7] & 0x06) == 2, "the iir bits re-asserted (50 kHz)");
    CHECK(chip[16] == 0x30 && chip[17] == 0x2A, "the volumes restored through the caves");
    CHECK(file_contains(MODDIR "/fir.sh", "amixer -q cset " MIXER " 4\n") &&
          file_contains(MODDIR "/fir.sh", "amixer -q cset " MIXER " 10\n"),
          "the Standard script closes with the saved shape, then the IIR cave");
    /* the saved DF = NOS: Standard re-engages the kernel's own NOS (the row
     * says NOS, the chip plays kernel-NOS via the unity table) */
    cap_get_ret = 7;
    fir_apply(2);
    fir_apply(0);
    CHECK(chip[37] == 0x05, "Standard with saved-NOS re-engages the kernel NOS cave");
    CHECK((dcache[7] & 0xE0) == 0, "shape 000: the honest programmable-FIR position");
    orig_get = NULL; cap_get_ret = 2;

    printf("== 207: the fresh-boot contract (the BOOT reconcile vs the A2l cache defaults) ==\n");
    fake_chip_reset(1);
    /* the SHIPPED kernels boot with the A2l cache set (patch hunk 9):
     * reg12 = 0x1A (DPLL 1), reg13 = 0xE0 (jitter eliminator ON) */
    chip[12] = dcache[12] = 0x1A;
    chip[13] = dcache[13] = 0xE0;
    unlink(MODDIR "/dpll"); unlink(MOD13_JIT); unlink(MOD13_DITH); unlink(MOD13_THD);
    {
        struct audio_status bst;
        char bpath[256];
        int d33;
        audio_state_path(bpath, sizeof bpath);
        unlink(bpath);
        dpsmod_actx_init();
        d33 = orig_get ? orig_get(33) : -1;   /* no saved filter: data33 unavailable */
        CHECK(d33 < 0, "fresh boot: the sysdata read unavailable (only the filter cset skips)");
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "fresh boot: the transitional import from the absent files");
        audio_reconcile(&g_actx, AUDIO_BOOT, &bst);
        fake_drain_testnode();                 /* the IIR merge + the reg-13 pattern ride the test node */
        CHECK((dcache[12] >> 4) == 0xF,
              "fresh boot: DPLL asserted to the DISPLAYED default 15 (the A2l cache 0x1A corrected)");
        CHECK(chip[12] == 0xFA, "fresh boot: the cache's reg 12 = 0xFA, the row and the hardware agree");
        CHECK((dcache[13] & 0xE0) == 0xC0,
              "fresh boot: reg13 asserted to the DISPLAYED all-off pattern (the A2l 0xE0 corrected)");
        CHECK(chip[13] == 0xC0, "fresh boot: chip reg 13 = 0xC0");
        CHECK((dcache[7] & 0x06) == 2, "fresh boot: IIR 50 kHz re-asserted (the absent default)");
        CHECK(access(MODDIR "/dpll", F_OK) != 0,
              "fresh boot: the row assert creates NO state files (the rows already claim the values)");
        /* an out-of-range saved filter no longer aborts the whole assert */
        orig_get = cap_get; cap_get_ret = 99;
        unlink(bpath);
        d33 = orig_get(33);
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "out-of-range boot: the import tolerates data33 99");
        audio_reconcile(&g_actx, AUDIO_BOOT, &bst);
        fake_drain_testnode();
        CHECK((dcache[12] >> 4) == 0xF,
              "out-of-range saved filter: only the filter cset skipped - the rows still assert");
        /* a picked DPLL is what boot asserts */
        write_state("dpll", "5");
        cap_get_ret = 2;
        unlink(bpath);
        d33 = orig_get(33);
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "picked-rows boot: dpll 5 + the saved filter 2 imported");
        audio_reconcile(&g_actx, AUDIO_BOOT, &bst);
        fake_drain_testnode();
        CHECK((dcache[12] >> 4) == 5, "a picked DPLL (5) is what boot asserts");
        CHECK((dcache[7] & 0xE0) == 0x00, "the saved filter 2's shape path landed (Fast Linear, mixer 0)");
        /* VER 53 (F8): a FIR character picked in the
         * first 6 s wins over the t+6 saved-filter cset - the cset would
         * disengage the just-picked personality (every stock shape path runs
         * the FIR-disable branch).  The reconciler's guard reads the CLAIM
         * (requested.fir != 0), exactly like the shipped fv != 0 check. */
        fir_apply(5);                       /* an early character pick, mid-boot (its own transaction) */
        dcache[7] = (dcache[7] & 0x1F) | (0x40 & 0xE0);   /* a known nonzero shape to watch */
        chip[7] = dcache[7];
        unlink(bpath);
        d33 = orig_get(33);                  /* data33 still reads 2 (the pick was a FIR character) */
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "F8: the boot load re-imports the picked character as the claim");
        CHECK(g_actx.requested.fir == 5 && g_actx.pending,
              "F8: the early pick's claim is the pending intent (the boot loop owns the chip)");
        audio_reconcile(&g_actx, AUDIO_BOOT, &bst);
        fake_drain_testnode();
        CHECK((dcache[7] & 0xE0) == 0x40,
              "F8: the early character pick survived the t+6 boot cset (the saved-filter cset was skipped)");
        CHECK(g_actx.pending && g_actx.requested.fir == 5 && g_actx.committed.fir == 0,
              "F8: the claim owns the chip - the personality rides the boot edge loop (the re-seeded committed stays at the power-on fact)");
        fir_apply(0);                      /* leave the world Standard: the pick's disengage commits */
        CHECK(!g_actx.pending && firchar_state() == 0, "F8 cleanup: Standard stands");
        orig_get = NULL; cap_get_ret = 2;
    }
    unlink(MODDIR "/dpll");
}

/* ---------------- build 206r4, VER 53 (report §29.13) --------------------
 * The VER-53 gates: the STOCK kernel table refused (the fir_hiby_ref
 * allow-list hole), the real failure paths (the sh() status seam: a
 * failed cave cset / script / Standard script all roll the state back and
 * run the reconcile), the boot give-up reconcile, and the gated-table
 * NOS routing (filt 7 / Standard-with-saved-NOS / the boot saved-7 cset
 * all stay away from the kernel cave while fir_kmem_dead is latched). */
static void ver53_fixes_scenario(void)
{
    printf("== VER 53: the STOCK kernel table is refused (the fir_hiby_ref hole) ==\n");
    fake_chip_reset(1);
    fir_kmem_gate_clear();                 /* VER 54: model a fresh boot */
    orig_get = cap_get; cap_get_ret = 4;    /* the saved DF shape for the reconciles */
    {
        /* fir_tab_of[6] IS the stock V1.3 stage-1 table (the "HiBy Ref"
         * personality reproduces HiBy's own designed pulse verbatim -
         * audit section F) - exactly what an UNPATCHED stock kernel holds
         * at 0x41d5a4.  VER 52's allow-list admitted it; the route would
         * have corrupted the stock rodata. */
        FILE *f = fopen(FIR_KMEM_PATH, "wb");
        if (f) { fseek(f, 0x41d5a4, SEEK_SET); fwrite(fir_tab_of[6], 4, 128, f); fclose(f); }
        unlink(MODDIR "/fir.sh");
        memset(fake_ram, 0, sizeof fake_ram);
        fir_apply(2);
        CHECK(access(MODDIR "/fir.sh", F_OK) == 0,
              "stock-table: the SCRIPT route ran (the identity check refused the stock table)");
        CHECK(chip[37] == 0x05, "stock-table: the apply still engages via the script");
        unsigned int tbl[128];
        FILE *kf = fopen(FIR_KMEM_PATH, "rb");
        CHECK(kf != NULL, "stock-table: the kmem file reads back");
        if (kf) {
            fseek(kf, 0x41d5a4, SEEK_SET);
            CHECK(fread(tbl, 4, 128, kf) == 128, "stock-table: the table reads back");
            fclose(kf);
            CHECK(memcmp(tbl, fir_tab_of[6], sizeof tbl) == 0,
                  "stock-table: NOTHING was written (the stock kernel's rodata survives - the VER 52 hole is closed)");
        }
    }

    printf("== VER 53: failed picks roll the state back (the sh() status seam) ==\n");
    fake_chip_reset(1);
    kmem_recreate();
    fir_kmem_gate_clear();                 /* VER 54: the stock-table leg above latched the gate - this leg needs the live route */
    firchar_write(0);
    /* (a) the cave cset fails mid-route: rc -2 -> rollback + reconcile */
    h_sh_exit_code = 1;
    h_sh_fail_sub = "Digital Filter' 8";    /* the kernel-table route's cave cset */
    fir_apply(4);
    CHECK(firchar_state() == 0,
          "cave-cset failure: the state ROLLED BACK to the previous character (the row claims what plays)");
    CHECK((dcache[7] & 0xE0) == (4 << 5),
          "cave-cset failure: the reconcile re-asserted the saved DF shape (the cave had cleared the bits)");
    h_sh_exit_code = 0; h_sh_fail_sub = NULL;
    /* (b) the script fails (identity-refused route -> script): rollback */
    {
        unsigned int junk[128];
        for (int i = 0; i < 128; i++) junk[i] = 0x600DF00Du + (unsigned)i;
        FILE *f = fopen(FIR_KMEM_PATH, "wb");
        if (f) { fseek(f, 0x41d5a4, SEEK_SET); fwrite(junk, 4, 128, f); fclose(f); }
        h_sh_exit_code = 1;
        h_sh_fail_sub = "fir.sh";
        firchar_write(0);
        fir_apply(3);
        CHECK(firchar_state() == 0,
              "script failure: the state rolled back (no pending pick is left claiming an unengaged character)");
        CHECK((dcache[7] & 0xE0) == (4 << 5),
              "script failure: the reconcile still re-asserted the saved shape");
        /* (c) Standard's own script fails.  VER 54 (the failed-pick
         * rule): the fake executor runs the script FULLY before
         * the status seam fails it - the end state is exactly the
         * "script died mid-close" case: the raw reg37 <- 0 LANDED, so the
         * chip is on the built-in shape and the row must say Standard.
         * The VER 53 assertion (state rolls back to the still-engaged
         * character) masked the defect - it claimed
         * prev while chip[37] == 0.  The state-aware reconcile re-reads
         * reg 37, VERIFIES the disengage, and commits Standard + the
         * saved-shape/volume reconcile. */
        firchar_write(3);
        fir_apply(0);
        CHECK(chip[37] == 0x00,
              "Standard failure: the disengage landed (reg37 == 0, fresh readback verified)");
        CHECK(firchar_state() == 0,
              "Standard failure: the state committed Standard - claiming the character would lie about what plays (the VER 53 mask)");
        CHECK((dcache[7] & 0xE0) == (4 << 5),
              "Standard failure: the reconcile ran (the shape bits + the volume restore)");
        h_sh_exit_code = 0; h_sh_fail_sub = NULL;
        kmem_recreate();
        fir_kmem_gate_clear();             /* VER 54: the junk table above latched the untrusted gate */
        firchar_write(0);
    }

    printf("== 207: the boot give-up reconciles instead of lying ==\n");
    fake_chip_reset(1);
    {
        struct audio_status bst;
        char bpath[256];
        int d33;
        unsigned int junk[128];
        for (int i = 0; i < 128; i++) junk[i] = 0x600DF00Du + (unsigned)i;
        FILE *f = fopen(FIR_KMEM_PATH, "wb");
        if (f) { fseek(f, 0x41d5a4, SEEK_SET); fwrite(junk, 4, 128, f); fclose(f); }
        h_sh_exit_code = 1;
        h_sh_fail_sub = "fir.sh";           /* every apply fails this stretch */
        firchar_write(3);
        dcache[7] &= 0x1F;                  /* a cleared shape baseline to watch */
        irq_fixture(300);
        audio_state_path(bpath, sizeof bpath);
        unlink(bpath);
        dpsmod_actx_init();
        d33 = orig_get ? orig_get(33) : -1;
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "give-up: the boot intent captured (fir 3 pending)");
        CHECK(g_actx.pending && g_actx.requested.fir == 3,
              "give-up: the boot machine waits for the rails");
        for (int i = 0; i < AUDIO_RETRY_MAX; i++) {
            irq_fixture(300 + i);           /* an audio edge per step */
            audio_reconcile(&g_actx, AUDIO_EDGE, &bst);
        }
        CHECK(bst.code == AUDIO_GAVE_UP, "the retry budget gives up (stop)");
        CHECK(firchar_state() == 0,
              "the give-up dropped the state back to Standard (the row no longer claims a character the chip never played)");
        CHECK((dcache[7] & 0xE0) == (4 << 5),
              "the give-up re-asserted the saved DF shape (repeated failed cave csets had cleared the bits)");
        CHECK(g_actx.committed.fir == 0 && !g_actx.pending,
              "the give-up persisted the VERIFIED state (Standard) and cleared the intent");
        h_sh_exit_code = 0; h_sh_fail_sub = NULL;
        kmem_recreate();
    }

    printf("== VER 53: a gated kernel table never feeds the NOS cave ==\n");
    fake_chip_reset(1);
    kmem_recreate();
    fir_kmem_gate_clear();                 /* VER 54: the give-up leg's junk table latched the gate - arm it HERE, via the knobs below */
    km_test_fail_swap = 100;
    km_test_fail_repair = 1;
    fir_apply(2);                           /* latches fir_kmem_dead via the failed repair */
    CHECK(fir_kmem_dead == 1, "gated-NOS: the dead latch armed");
    km_test_fail_swap = -1; km_test_fail_repair = 0;
    {
        /* the kernel table holds personality 3: if the NOS cave ran it
         * would upload THAT as "NOS" - the gate must route around it */
        FILE *f = fopen(FIR_KMEM_PATH, "wb");
        if (f) { fseek(f, 0x41d5a4, SEEK_SET); fwrite(fir_tab_of[3], 4, 128, f); fclose(f); }
        memset(fake_ram, 0, sizeof fake_ram);
        firchar_write(2);
        sds_key = sds_val = -1;
        filt_apply(7);                      /* the DF picker's NOS entry: gated -> the raw script */
        fake_drain_testnode();
        CHECK(firchar_state() == 0, "gated-NOS: the DF pick still reset firchar (the state committed on success)");
        CHECK(sds_key == 33 && sds_val == 7, "gated-NOS: data33 = 7 committed");
        CHECK(chip[37] == 0x05, "gated-NOS: the raw NOS engage reached the chip");
        CHECK(fake_ram_is(1),
              "gated-NOS: the chip RAM holds the UNITY pulse (the cave never uploaded the personality-3 table)");
        /* Standard with saved NOS while gated: the raw upload too */
        cap_get_ret = 7;                  /* the saved filter IS NOS for this leg */
        firchar_write(2);
        fir_apply(0);
        CHECK(chip[37] == 0x05, "gated-NOS Standard: the raw NOS engage ran (saved NOS stays true)");
        CHECK(fake_ram_is(1), "gated-NOS Standard: the unity pulse in the RAM, not the gated table");
        CHECK(firchar_state() == 0, "gated-NOS Standard: the state landed at Standard");
        cap_get_ret = 4;
        /* the boot saved-7 cset is skipped while gated (raw writes cannot
         * land at rails-down t+6) - the OTHER rows still assert.  The
         * shipped leg modeled the boot thread's STALE read of 7; the
         * reconciler reads data33 once at t+6, so the live read IS 7 and
         * the skip's reason is the gate itself (boot_df_cset refuses) */
        chip[12] = dcache[12] = 0x1A;       /* re-seed the A2l cache default */
        cap_get_ret = 7;                     /* the saved filter IS NOS for the boot read */
        {
            struct audio_status bst;
            char bpath[256];
            int d33;
            audio_state_path(bpath, sizeof bpath);
            unlink(bpath);
            dpsmod_actx_init();
            d33 = orig_get(33);
            CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
                  "gated-NOS boot: the saved NOS imported as the boot intent");
            CHECK(g_actx.requested.df_shape == 7, "gated-NOS boot: the claim is the saved NOS");
            audio_reconcile(&g_actx, AUDIO_BOOT, &bst);
            fake_drain_testnode();
            CHECK(chip[37] == 0x05, "gated-NOS boot: the cset was SKIPPED (nothing re-engaged differently)");
            CHECK((dcache[12] >> 4) == 0xF,
                  "gated-NOS boot: the skip is surgical - the DPLL row still asserted (0x1A corrected)");
        }
    }
    fir_kmem_gate_clear();                 /* VER 54: model the next boot (the latch + its persisted file) */
    orig_get = NULL; cap_get_ret = 2;
}

/* ---------------- build 206r4, VER 54 (report §29.13) --------------------
 * The VER-54 gates (the failed-pick reconcile, the per-edge tick, the
 * persistent kernel-table gate, the stale-restore check; the scrobbler
 * STALL issue is ACCEPTED
 * AS-IS - the owner's call, documented in the report/spec):
 *   1. the STATE-AWARE failed-pick reconcile - a failed pick from an
 *      ENGAGED previous character KEEPS it (state == prev AND chip[37] ==
 *      5, the disengaging stock-shape reconcile skipped); a failed
 *      Standard whose disengage landed commits Standard (state == 0,
 *      chip[37] == 0, the saved shape reconciled);
 *   2. a failed boot edge reconciles IMMEDIATELY under the same lock hold
 *      (the saved shape re-asserted on edge 1, the row kept until the
 *      budget), not only at give-up;
 *   4. the kernel-table gate is armed on identity refusal/read failure,
 *      PERSISTED across restarts (the kmemgate file), never blind-repaired
 *      in the untrusted arm (the junk table survives a restart), cleared by
 *      the read-only re-check after the table resets, self-healed in the
 *      dirty arm, and the post-cset restore is READ-VERIFIED (the
 *      stale-bytes seam latches where a plain write() return saw success);
 *   5. the give-up hands the chip to a mid-window pick (the budget resets
 *      on adopt), the t+6 guard re-reads data33 under the lock, a failed
 *      gated raw-NOS pick runs the volume/iir restore cset, and the
 *      IIR/DPLL/reg-13/scale rows commit their state files only on a
 *      successful apply. */
static void ver54_fixes_scenario(void)
{
    unsigned int junk[128];
    for (int i = 0; i < 128; i++) junk[i] = 0x600DF00Du + (unsigned)i;

    printf("== VER 54: a failed pick KEEPS the engaged previous character ==\n");
    fake_chip_reset(1);
    kmem_recreate();
    fir_kmem_gate_clear();
    orig_get = cap_get; cap_get_ret = 4;      /* the saved DF shape for the reconciles */
    firchar_write(3);
    fir_apply(3);                             /* healthy apply: Deep Soft engaged via the kernel route */
    CHECK(chip[37] == 0x05, "issue 1 setup: the previous character engaged");
    h_sh_exit_code = 1;
    h_sh_fail_sub = "Digital Filter' 8";      /* the kernel-table route's cave cset fails */
    fir_apply(4);                            /* the pick that does not land */
    h_sh_exit_code = 0; h_sh_fail_sub = NULL;
    CHECK(firchar_state() == 3,
          "issue 1: the failed pick KEPT the previous character (the row claims what plays)");
    CHECK(chip[37] == 0x05,
          "issue 1: the chip still answers ENGAGED (reg37 == 5, freshly verified)");
    CHECK((dcache[7] & 0xE0) == 0,
          "issue 1: the disengaging stock-shape reconcile was SKIPPED (the old code re-asserted the saved shape and silently disengaged the character)");
    CHECK(fake_ram_is(4),
          "issue 1 residual (documented): the cave uploaded the FAILED pick's table - reg37 cannot say WHICH table is engaged, so the kept row may claim 3 while the RAM holds 4; the alternative (the disengaging reconcile) was strictly worse");

    printf("== VER 54: a failed Standard commits when the disengage landed ==\n");
    {
        FILE *f = fopen(FIR_KMEM_PATH, "wb");
        if (f) { fseek(f, 0x41d5a4, SEEK_SET); fwrite(junk, 4, 128, f); fclose(f); }
        fir_kmem_gate_clear();
        firchar_write(3);
        fir_apply(3);                         /* the identity-refused route engages via the script */
        CHECK(chip[37] == 0x05, "issue 1b setup: the character engaged (script route)");
        h_sh_exit_code = 1;
        h_sh_fail_sub = "fir.sh";             /* Standard's script runs the reg37 clear, then "fails" */
        fir_apply(0);
        h_sh_exit_code = 0; h_sh_fail_sub = NULL;
        CHECK(chip[37] == 0x00,
              "issue 1b: the disengage landed (the raw reg37 <- 0 ran before the script's status failed)");
        CHECK(firchar_state() == 0,
              "issue 1b: the state committed Standard - claiming the character would lie about what plays (reg37 verified 0)");
        CHECK((dcache[7] & 0xE0) == (4 << 5),
              "issue 1b: the saved DF shape reconciled (the built-in filter is what plays)");
        kmem_recreate();
        fir_kmem_gate_clear();
        firchar_write(0);
    }

    printf("== VER 54: a failed boot edge reconciles immediately; the give-up hands off to a mid-window pick ==\n");
    fake_chip_reset(0);                       /* rails down: nothing can verify, everything fails */
    {
        struct audio_status bst;
        char bpath[256];
        int d33;
        FILE *f = fopen(FIR_KMEM_PATH, "wb");
        if (f) { fseek(f, 0x41d5a4, SEEK_SET); fwrite(junk, 4, 128, f); fclose(f); }
        fir_kmem_gate_clear();
        firchar_write(3);
        irq_fixture(600);
        audio_state_path(bpath, sizeof bpath);
        unlink(bpath);
        dpsmod_actx_init();
        d33 = orig_get ? orig_get(33) : -1;
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "issue 2: the boot intent captured (fir 3 pending)");
        CHECK(g_actx.pending && g_actx.requested.fir == 3,
              "issue 2: the boot machine waits on the rails");
        dcache[7] &= 0x1F;                     /* the cleared-shape baseline to watch */
        h_sh_exit_code = 1;
        h_sh_fail_sub = "fir.sh";             /* every apply fails this stretch */
        for (int i = 0; i < AUDIO_RETRY_MAX - 1; i++) {
            irq_fixture(601 + i);
            audio_reconcile(&g_actx, AUDIO_EDGE, &bst);
            CHECK(bst.code == AUDIO_PENDING, "issue 2: the failed edges keep the loop waiting");
            if (i == 0) {
                CHECK((dcache[7] & 0xE0) == (4 << 5),
                      "issue 2: the FIRST failed edge re-asserted the saved DF shape IMMEDIATELY (the VER 53 code waited for the give-up - a one-edge-then-pause session stayed shape-cleared for 24 h)");
                CHECK(firchar_state() == 3,
                      "issue 2: the row still claims the character (the budget, not the edge, owns the reset)");
            }
        }
        CHECK(g_actx.retries == AUDIO_RETRY_MAX - 1, "issue 2 setup: one edge short of the give-up budget");
        /* the pick lands mid-window - between the last failed edge and the
         * give-up.  The converted world's single ctx->mx serializes the
         * pick's transaction against the boot loop by construction (the
         * old check-between-locks window cannot reappear), so the honest
         * model is the pick as its OWN request: it supersedes the pending
         * boot intent, commits its own change, and resets the budget -
         * the give-up never fires and never stomps the pick */
        h_sh_exit_code = 0; h_sh_fail_sub = NULL;
        fake_rails = 1;                        /* the rails come up as the user picks */
        kmem_recreate();
        fir_apply(5);                          /* the mid-window pick - its OWN transaction */
        CHECK(firchar_state() == 5,
              "issue 5: the give-up did NOT reset the mid-window pick's state (it never fired)");
        CHECK(!g_actx.pending && g_actx.committed.fir == 5,
              "issue 5: the give-up handed the chip to the newer pick (no stop, no reconcile-stomp)");
        CHECK(g_actx.retries == 0,
              "issue 5: the pick RESET the retry budget (the pick does not inherit the failed character's attempts)");
        irq_fixture(611);
        audio_reconcile(&g_actx, AUDIO_EDGE, &bst);
        CHECK(bst.code == AUDIO_APPLIED && chip[37] == 0x05,
              "issue 5: the next edge re-applies NOTHING (the pick's verified commit stands)");
        firchar_write(0);
        kmem_recreate();
        fir_kmem_gate_clear();
    }

    printf("== VER 54: the kernel-table gate persists, is never blind-repaired, and self-heals ==\n");
    fake_chip_reset(1);
    {
        /* (a) the identity refusal ARMS the untrusted gate and persists it */
        FILE *f = fopen(FIR_KMEM_PATH, "wb");
        if (f) { fseek(f, 0x41d5a4, SEEK_SET); fwrite(junk, 4, 128, f); fclose(f); }
        fir_kmem_gate_clear();
        firchar_write(0);
        fir_apply(3);                         /* refused -> the script route */
        CHECK(fir_kmem_dead == 1,
              "issue 4: the identity refusal ARMED the gate (a stock/junk table must never reach a later cset 8)");
        CHECK(fir_kmem_repairable == 0,
              "issue 4: the refusal is the UNTRUSTED arm - the table is never written");
        CHECK(access(MODDIR "/kmemgate", F_OK) == 0,
              "issue 4: the gate PERSISTED to the state file");
        /* (b) the player restarts: the process state is gone, the file re-arms it */
        fir_kmem_dead = 0; fir_kmem_repairable = 0;   /* the process died */
        fir_kmem_gate_load();
        CHECK(fir_kmem_dead == 1 && fir_kmem_repairable == 0,
              "issue 4: the restart re-armed the gate from the file (a crashed process's latch survives)");
        /* (c) the restarted process NEVER blind-writes: the junk table survives */
        unlink(MODDIR "/fir.sh");
        fir_apply(5);
        CHECK(access(MODDIR "/fir.sh", F_OK) == 0,
              "issue 4: the gated route used the script (no unity write into an unknown kernel)");
        {
            unsigned int tbl[128] = {0};
            FILE *kf = fopen(FIR_KMEM_PATH, "rb");
            if (kf) { fseek(kf, 0x41d5a4, SEEK_SET); fread(tbl, 4, 128, kf); fclose(kf); }
            CHECK(memcmp(tbl, junk, sizeof tbl) == 0,
                  "issue 4: the junk table SURVIVED the restarted gated process (never blind-repaired)");
        }
        /* (d) a reboot resets the kernel table from the image: the read-only
         * re-check clears the persisted gate and the route comes back */
        kmem_recreate();
        fir_apply(2);
        CHECK(fir_kmem_dead == 0,
              "issue 4: the read-only re-check cleared the gate (the table reads ours again)");
        CHECK(access(MODDIR "/kmemgate", F_OK) != 0,
              "issue 4: the gate file was unlinked on the verified clear");
        CHECK(chip[37] == 0x05, "issue 4: the kernel-table route carried the apply after the clear");
        /* (e) the DIRTY arm (our own broken swap) persists too - and self-heals */
        fir_kmem_gate_clear();
        kmem_recreate();
        km_test_fail_swap = 100;
        km_test_fail_repair = 1;
        fir_apply(2);                         /* partial write + failed repair -> the dirty latch */
        CHECK(fir_kmem_dead == 1 && fir_kmem_repairable == 1,
              "issue 4: the broken swap latched the DIRTY gate (repairable)");
        CHECK(access(MODDIR "/kmemgate", F_OK) == 0,
              "issue 4: the dirty latch persisted to the state file");
        km_test_fail_swap = -1; km_test_fail_repair = 0;
        fir_kmem_dead = 0; fir_kmem_repairable = 0;   /* the process died mid-swap */
        fir_kmem_gate_load();
        CHECK(fir_kmem_dead == 1 && fir_kmem_repairable == 1,
              "issue 4: the restart re-armed the DIRTY gate from the file");
        fir_apply(3);                         /* the entry repair succeeds -> gate cleared -> kernel route */
        CHECK(fir_kmem_dead == 0,
              "issue 4: the verified repair un-latched the dirty gate after the restart");
        CHECK(chip[37] == 0x05, "issue 4: the kernel-table route carried the apply after the repair");
        /* (f) the post-cset restore is READ-VERIFIED: stale bytes latch */
        fir_kmem_gate_clear();
        kmem_recreate();
        km_test_stale_repair = 1;             /* unity writes "succeed" but write nothing */
        firchar_write(0);
        fir_apply(4);
        CHECK(chip[37] == 0x05, "issue 4f: the personality engaged (the cave ran)");
        CHECK(fake_ram_is(4), "issue 4f: the cave uploaded personality 4 (the swap landed)");
        CHECK(fir_kmem_dead == 1 && fir_kmem_repairable == 1,
              "issue 4f: the STALE restore latched the gate (write ok, bytes stale - VER 53's plain write() return saw success and latched nothing)");
        km_test_stale_repair = 0;
        fir_apply(2);                         /* the latched dirty gate repairs the personality-4 table first */
        CHECK(fir_kmem_dead == 0, "issue 4f: the verified repair healed the stale table");
        fir_kmem_gate_clear();
    }

    printf("== VER 54: the t+6 guard re-reads data33 under the lock ==\n");
    fake_chip_reset(1);
    kmem_recreate();
    fir_kmem_gate_clear();
    firchar_write(0);
    orig_get = cap_get; cap_get_ret = 2;      /* the boot thread's STALE read: saved filter 2 */
    {
        struct audio_status bst;
        char bpath[256];
        int d33;
        audio_state_path(bpath, sizeof bpath);
        unlink(bpath);
        dpsmod_actx_init();
        d33 = orig_get(33);
        CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
              "F8b: the boot intent captured with the STALE saved filter 2");
        CHECK(g_actx.requested.df_shape == 2, "F8b: the boot intent claims the saved filter 2");
        cap_get_ret = 4;                      /* the user re-picked the DF row to Apodizing at t+5.9 */
        dcache[7] = (dcache[7] & 0x1F) | (2 << 5); /* the pick's own cset landed: shape 2 */
        chip[7] = dcache[7];
        audio_reconcile(&g_actx, AUDIO_BOOT, &bst);
        fake_drain_testnode();
        CHECK((dcache[7] & 0xE0) == (2 << 5),
              "F8b: the stale saved-filter cset was SKIPPED (the pick's shape stands - the moved data33 is adopted AS TRUTH)");
        CHECK((dcache[12] >> 4) == 0xF,
              "F8b: the skip is surgical - the DPLL row still asserted");
        CHECK(g_actx.requested.df_shape == 4 && g_actx.committed.df_shape == 4,
              "F8b: the moved data33 owns both views (diff = 0, the budget reset)");
    }

    printf("== VER 54: a failed gated raw-NOS pick restores the volumes ==\n");
    fake_chip_reset(1);
    {
        FILE *f = fopen(FIR_KMEM_PATH, "wb");
        if (f) { fseek(f, 0x41d5a4, SEEK_SET); fwrite(junk, 4, 128, f); fclose(f); }
        fir_kmem_gate_clear();
        write_state("iir", "0");
        fir_apply(1);                         /* the identity refusal arms the gate; the script engages */
        CHECK(fir_kmem_dead == 1 && fir_kmem_repairable == 0,
              "gated-NOS failure setup: the gate armed (untrusted) via the refusal");
        n_cset9 = 0;
        h_sh_exit_code = 1;
        h_sh_fail_sub = "fir.sh";             /* the raw script "fails" after its mutes */
        sds_key = sds_val = -1;
        filt_apply(7);                        /* the DF picker's gated NOS entry */
        h_sh_exit_code = 0; h_sh_fail_sub = NULL;
        CHECK(sds_key == -1 && sds_val == -1,
              "gated-NOS failure: data33 NOT committed (the apply failed)");
        CHECK(firchar_state() == 1,
              "gated-NOS failure: firchar untouched (the Digital Filter pick's reset is success-gated)");
        CHECK(chip[16] != 0xFF && chip[17] != 0xFF,
              "gated-NOS failure: the volumes are not left raw-muted");
        CHECK(n_cset9 >= 2,
              "gated-NOS failure: the volume/iir restore cset ran after the failed script (%lu IIR-cave csets)", n_cset9);
        kmem_recreate();
        fir_kmem_gate_clear();
        firchar_write(0);
    }

    printf("== VER 54: the IIR/DPLL/reg-13/scale rows commit only on success ==\n");
    fake_chip_reset(1);
    /* the IIR row worker (the 300 ms debounce needs spacing between calls) */
    write_state("iir", "0");
    usleep(400 * 1000);
    h_sh_exit_code = 1;
    h_sh_fail_sub = "Digital Filter' 10";     /* the toggle's 9+v cset */
    iir_case_worker();
    CHECK(iir_state() == 0,
          "IIR commit: the failed cset did NOT commit the state file (the row keeps the previous bandwidth)");
    usleep(400 * 1000);
    h_sh_exit_code = 0; h_sh_fail_sub = NULL;
    iir_case_worker();
    CHECK(iir_state() == 1, "IIR commit: the successful cset committed");
    /* the DPLL picker apply */
    write_state("dpll", "15");
    h_sh_exit_code = 1;
    h_sh_fail_sub = "Set Dpll";
    dpll_apply(2);                            /* picker index 2 = DPLL 5 */
    CHECK(dpll_state() == 15,
          "DPLL commit: the failed cset did NOT commit the state file");
    h_sh_exit_code = 0; h_sh_fail_sub = NULL;
    dpll_apply(2);
    CHECK(dpll_state() == 5, "DPLL commit: the successful cset committed");
    /* the reg-13 row worker: the test node itself cannot be opened */
    unlink(MOD13_JIT);
    usleep(400 * 1000);
    h_fail_testnode = 1;
    reg13_case_worker(0);
    h_fail_testnode = 0;
    CHECK(access(MOD13_JIT, F_OK) != 0,
          "reg-13 commit: the failed apply did NOT commit the state file");
    usleep(400 * 1000);
    reg13_case_worker(0);
    CHECK(access(MOD13_JIT, F_OK) == 0, "reg-13 commit: the successful apply committed");
    unlink(MOD13_JIT);
    /* the scale dialogs' live apply */
    sc.row = 9; sc.cur = 2;
    write_state("iir", "0");
    h_sh_exit_code = 1;
    h_sh_fail_sub = "Digital Filter' 11";     /* the scale's 9+cur cset */
    scale_apply();
    CHECK(iir_state() == 0,
          "scale commit: the failed IIR move did NOT commit the state file");
    h_sh_exit_code = 0; h_sh_fail_sub = NULL;
    scale_apply();
    CHECK(iir_state() == 2, "scale commit: the successful IIR move committed");
    sc.row = 10; sc.cur = 2;
    write_state("dpll", "15");
    h_sh_exit_code = 1;
    h_sh_fail_sub = "Set Dpll";
    scale_apply();
    CHECK(dpll_state() == 15,
          "scale commit: the failed DPLL move did NOT commit the state file");
    h_sh_exit_code = 0; h_sh_fail_sub = NULL;
    scale_apply();
    CHECK(dpll_state() == 5, "scale commit: the successful DPLL move committed");
    /* leave the harness's no-hooks state */
    orig_get = NULL; cap_get_ret = 2;
    fir_kmem_gate_clear();
}

/* ================= 207 Phase 1 (step 3): the reconciler over the REAL legacy
 * route (audio_hw_legacy_ops).  the VER 53/54 fix scenarios assert the shipped CALLERS'
 * end states; this scenario drives the SAME legs through audio_request()
 * and asserts BOTH surfaces: the chip (chip[]/dcache[]/fake_ram) and the
 * new committed/persisted state (audio.conf), so the step-4 caller
 * conversion can flip to the reconciler with the end states already
 * pinned.  The status vocabulary differs from the shipped callers (they
 * have no status enum); the END STATES must not. */
#define RQ_FIR(v) (&(struct audio_change){ AUDIO_CH_FIR, (v), 0, 0, 0, 0 })
static void reconciler_legacy_scenario(void)
{
    struct audio_ctx actx;
    struct audio_status ast;
    char apath[256];
    audio_state_path(apath, sizeof apath);
    unlink(apath);                       /* a clean state slate for the scenario */
    rmdir(MODDIR "/state/legacy");

    printf("== 207: the reconciler engages via the real kernel-table route ==\n");
    fake_chip_reset(1);
    kmem_recreate();
    fir_kmem_gate_clear();
    orig_get = cap_get; cap_get_ret = 4;  /* the saved DF shape for the closes */
    audio_ctx_init(&actx, &audio_hw_legacy_ops);
    audio_request(&actx, RQ_FIR(2), AUDIO_USER, &ast);
    CHECK(ast.code == AUDIO_APPLIED, "reconciler: the pick applied through fir_apply_seq");
    CHECK(chip[37] == 0x05, "reconciler: the chip answers ENGAGED (reg37 == 5)");
    CHECK(fake_ram_is(2), "reconciler: the cave uploaded OUR table (the kmem swap -> cset 8 chain)");
    CHECK(actx.committed.fir == 2 && actx.disk.cfg.fir == 2,
          "reconciler: committed + the PERSISTED state both claim character 2");
    CHECK(actx.disk.generation == 1,
          "reconciler: the logical change is ONE committed write (generation 1)");
    CHECK(actx.observed.engaged == -1 && actx.observed.table_unverified,
          "reconciler: the LEGACY observation is honest - reg37 cannot name the table (the §29.13 residual, spec §5 last row)");
    {   /* 207 step 5: the runtime/status snapshot under the REAL route */
        char sp[300], b[1200];
        snprintf(sp, sizeof sp, "%s/runtime/status", DPSMOD_STATE_DIR);
        FILE *f = fopen(sp, "r");
        size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
        if (f) fclose(f);
        b[n] = 0;
        CHECK(n > 0 && strstr(b, "audio_code=applied\n") &&
              strstr(b, "audio_effective_fir=2\n") &&
              strstr(b, "audio_generation=1\n"),
              "reconciler: runtime/status tracks the commit (the step-5 snapshot)");
        CHECK(n > 0 && strstr(b, "audio_table_unverified=1\n"),
              "reconciler: the snapshot reports the legacy table-identity residual honestly");
    }

    printf("== 207: the failed pick KEEPS the engaged character (the\n"
           "   VER-54 failed-pick rule, through the reconciler) ==\n");
    h_sh_exit_code = 1;
    h_sh_fail_sub = "Digital Filter' 8";  /* the kernel-table route's cave cset */
    audio_request(&actx, RQ_FIR(4), AUDIO_USER, &ast);
    h_sh_exit_code = 0; h_sh_fail_sub = NULL;
    CHECK(ast.code == AUDIO_KEPT_PREV,
          "reconciler: the failed pick's status is KEPT_PREV");
    CHECK(actx.committed.fir == 2 && actx.disk.cfg.fir == 2,
          "reconciler: the kept character is committed AND persisted (the row claims what plays)");
    CHECK(chip[37] == 0x05,
          "reconciler: the chip still answers ENGAGED (reg37 == 5, the verify just ran)");
    CHECK((dcache[7] & 0xE0) == 0,
          "reconciler: the disengaging stock-shape close was SKIPPED (the kept character survives)");
    CHECK(fake_ram_is(4),
          "reconciler: the documented residual - the failed cave uploaded pick 4's table behind reg37; the kept state claims 2, degraded, never disengaged");

    printf("== 207: the Standard close lands through the reconciler ==\n");
    audio_request(&actx, RQ_FIR(0), AUDIO_USER, &ast);
    CHECK(ast.code == AUDIO_APPLIED, "reconciler: the Standard close applied");
    CHECK(actx.committed.fir == 0, "reconciler: Standard committed");
    CHECK(chip[37] == 0x00, "reconciler: the chip answers DISENGAGED (reg37 == 0)");
    CHECK((dcache[7] & 0xE0) == (4 << 5),
          "reconciler: the close re-asserted the SAVED DF shape (cap_get 4 -> shape bits 100)");

    printf("== 207: the identity-refused route falls back to the script\n"
           "   (the VER-53 stock-table leg, through the reconciler) ==\n");
    {
        FILE *f = fopen(FIR_KMEM_PATH, "wb");
        if (f) { fseek(f, 0x41d5a4, SEEK_SET); fwrite(fir_tab_of[6], 4, 128, f); fclose(f); }
        unlink(MODDIR "/fir.sh");
        audio_request(&actx, RQ_FIR(3), AUDIO_USER, &ast);
        CHECK(ast.code == AUDIO_APPLIED,
              "reconciler: the stock table was REFUSED, the script route engaged");
        CHECK(chip[37] == 0x05, "reconciler: the script route engaged the character");
        unsigned int tbl[128];
        FILE *kf = fopen(FIR_KMEM_PATH, "rb");
        int untouched = 0;
        if (kf) {
            fseek(kf, 0x41d5a4, SEEK_SET);
            if (fread(tbl, 4, 128, kf) == 128)
                untouched = memcmp(tbl, fir_tab_of[6], sizeof tbl) == 0;
            fclose(kf);
        }
        CHECK(untouched,
              "reconciler: the stock kernel's rodata survived (NOTHING was written)");
    }

    printf("== 207: a FAILED persisted write retries on\n"
           "   the next commit - the disk view never claims a write that did not\n"
           "   land ==\n");
    {
        struct stat sst;
        CHECK(stat(MODDIR "/state", &sst) == 0,
              "the state dir exists (the earlier commits created it)");
        int gen_before = actx.disk.generation;
        CHECK(chmod(MODDIR "/state", 0555) == 0,
              "the state dir goes read-only (the forced save failure)");
        audio_request(&actx, RQ_FIR(2), AUDIO_USER, &ast);
        CHECK(ast.code == AUDIO_APPLIED,
              "the pick applies through the chip route (the save failure is orthogonal)");
        CHECK(actx.committed.fir == 2, "in-memory committed moved to 2");
        CHECK(actx.disk.cfg.fir == 3,
              "the FAILED save ROLLED the disk view back (still 3, not 2)");
        CHECK(actx.disk.generation == gen_before,
              "the generation did not advance on the failed write");
        chmod(MODDIR "/state", 0755);
        audio_request(&actx, RQ_FIR(2), AUDIO_USER, &ast);
        CHECK(actx.disk.cfg.fir == 2 && actx.disk.generation == gen_before + 1,
              "the retried identical commit persists (exactly one more committed write)");
        {
            FILE *f = fopen(apath, "r");
            char b[256];
            size_t nn = f ? fread(b, 1, sizeof b - 1, f) : 0;
            if (f) fclose(f);
            b[nn] = 0;
            CHECK(nn > 0 && strstr(b, "fir=2\n") && strstr(b, "generation=") != NULL,
                  "the file on disk really holds the retried state (fir=2)");
        }
    }

    /* leave the harness's clean state for the batteries below */
    kmem_recreate();
    fir_kmem_gate_clear();
    orig_get = NULL; cap_get_ret = 2;
    unlink(apath);
    /* the transitional mirror's files too (the batteries below assume
     * their own baselines; leave nothing behind) */
    unlink(MODDIR "/firchar"); unlink(MODDIR "/iir"); unlink(MODDIR "/dpll");
    unlink(MOD13_JIT); unlink(MOD13_DITH); unlink(MOD13_THD);
}

/* 207 Phase 3 §5 step 4: the kernel FIR ABI route.  The same §5 end
 * states as the legacy scenario, driven through the ABI backend selected
 * by audio_hw_detect (the fake ABI node model above), plus the ABI-only
 * legs: the selection fallback, the NAMED observation (the §29.13
 * residual closed), the refused record (nothing ran), and the
 * mid-transaction failure over a kept character (the kernel NAMES it -
 * legacy reg 37 could not). */
static void reconciler_kernel_scenario(void)
{
    struct audio_ctx actx;
    struct audio_status ast;
    char apath[256];
    audio_state_path(apath, sizeof apath);
    unlink(apath);
    rmdir(MODDIR "/state/legacy");

    printf("== 207 Phase 3: the kernel FIR ABI - selection + the route ==\n");
    fake_chip_reset(1);
    orig_get = cap_get; cap_get_ret = 4;    /* the saved DF shape (4) for closes */

    /* (1) the missing node: the detect falls back to LEGACY (one transport line) */
    unlink(DPSMOD_FIR_SYSFS_ROOT "/fir_status");
    khw_ready = 0;                          /* same TU: re-run the detect */
    CHECK(audio_hw_detect() == &audio_hw_legacy_ops,
          "abi: a missing fir_status keeps the LEGACY ops");
    CHECK(!strcmp(audio_hw_transport(), "legacy"),
          "abi: the transport line says legacy");

    /* (2) fir_status reports ABI 1: the kernel table activates - the
     * table-transaction ops overridden, the row/DF ops stay legacy */
    mkdir(DPSMOD_FIR_SYSFS_ROOT, 0755);
    memset(&fabi, 0, sizeof fabi);
    fabi_reject = fabi_i2c_fail = fabi_fail_volumes = fabi_writes = 0;
    fabi_status_write();
    khw_ready = 0;
    const struct audio_hw_ops *kh = audio_hw_detect();
    CHECK(kh != &audio_hw_legacy_ops && kh->fir_apply_seq == khw_fir_apply_seq,
          "abi: fir_status abi=1 selects the KERNEL backend");
    CHECK(!strcmp(audio_hw_transport(), "kernel-abi1"),
          "abi: the transport line says kernel-abi1");
    CHECK(kh->apply_df_shape == lhw_apply_df_shape,
          "abi: the row/DF ops stay the LEGACY adapters (the transaction-only override)");

    audio_ctx_init(&actx, kh);

    /* (3) a personality pick: ONE record write; the status NAMES the table */
    audio_request(&actx, RQ_FIR(3), AUDIO_USER, &ast);
    CHECK(ast.code == AUDIO_APPLIED, "abi: the pick applied through fir_apply");
    CHECK(fabi_writes == 1, "abi: the apply was ONE sysfs record write (the process budget)");
    CHECK(fabi.active == 1 && fabi.personality == 3 && fabi.reg37 == 5,
          "abi: the fake kernel engaged personality 3");
    CHECK(actx.committed.fir == 3 && actx.disk.cfg.fir == 3,
          "abi: committed + the PERSISTED state both claim character 3");
    CHECK(actx.observed.engaged == 3 && !actx.observed.table_unverified,
          "abi: the observation NAMES the table - the §29.13 residual CLOSED");
    CHECK(kh->fir_verify_engaged(kh->ctx, 3) == 0 &&
          kh->fir_verify_engaged(kh->ctx, 2) != 0,
          "abi: the engaged verify is CONCLUSIVE per personality (legacy reg 37 could not)");
    {   /* the runtime/status snapshot reports the closed residual */
        char sp[300], b[1200];
        snprintf(sp, sizeof sp, "%s/runtime/status", DPSMOD_STATE_DIR);
        FILE *f = fopen(sp, "r");
        size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
        if (f) fclose(f);
        b[n] = 0;
        CHECK(n > 0 && strstr(b, "audio_table_unverified=0\n"),
              "abi: runtime/status reports the table VERIFIED (legacy says 1)");
    }

    /* (4) the Standard close: REVERT folds into the same node */
    audio_request(&actx, RQ_FIR(0), AUDIO_USER, &ast);
    CHECK(ast.code == AUDIO_APPLIED, "abi: the Standard close applied (REVERT)");
    CHECK(fabi.active == 0 && fabi.reg37 == 0, "abi: the fake kernel disengaged");
    CHECK(fabi_writes == 2, "abi: the close was ONE more record write");
    CHECK(actx.committed.fir == 0, "abi: Standard committed");

    /* (5) a refused record (the write REJECTED): nothing ran, the state stands */
    fabi_reject = 1;
    audio_request(&actx, RQ_FIR(5), AUDIO_USER, &ast);
    fabi_reject = 0;
    CHECK(ast.code == AUDIO_REFUSED,
          "abi: the refused record leaves REFUSED (nothing ran)");
    CHECK(actx.committed.fir == 0 && fabi.personality == 0,
          "abi: the committed state + the chip stand");

    /* (6) a mid-transaction I2C failure over a kept character: the kernel
     * NAMES the survivor - legacy reg 37 could only say "a character" */
    audio_request(&actx, RQ_FIR(3), AUDIO_USER, &ast);
    CHECK(ast.code == AUDIO_APPLIED, "abi: character 3 re-engaged");
    fabi_i2c_fail = 1;
    audio_request(&actx, RQ_FIR(2), AUDIO_USER, &ast);
    fabi_i2c_fail = 0;
    CHECK(ast.code == AUDIO_KEPT_PREV,
          "abi: the failed apply KEPT the engaged character (the §5 row-1 policy)");
    CHECK(actx.committed.fir == 3 && actx.observed.engaged == 3 &&
          !actx.observed.table_unverified,
          "abi: the kept character is NAMED by the kernel status (the residual closed)");
    CHECK(fabi.last_error == -121 && fabi.generation >= 4,
          "abi: the failure is in the STATUS (no dmesg parsing), the generation counted the attempt");

    /* (7) the degraded volume restore: the table landed, the apply is
     * NOT clean - the reconcile must not claim a verified commit */
    fabi_fail_volumes = 1;
    audio_request(&actx, RQ_FIR(5), AUDIO_USER, &ast);
    fabi_fail_volumes = 0;
    CHECK(ast.code != AUDIO_APPLIED,
          "abi: the degraded restore is never an APPLIED");
    CHECK(actx.committed.fir == 5 && actx.observed.engaged == 5,
          "abi: the §5 row-3 reconcile commits the NAMED engagement (the chip claims what plays)");
    CHECK(fabi.active == 1 && fabi.personality == 5,
          "abi: the fake kernel engaged 5 despite the degraded restore");

    /* (8) the saved-NOS disengage exception: active=0 + reg37==5 (the
     * kernel's stock NOS) verifies with data33 == 7 */
    fabi.active = 0; fabi.personality = 0; fabi.reg37 = 5;
    fabi_status_write();
    cap_get_ret = 7;
    CHECK(kh->fir_verify_disengaged(kh->ctx) == 0,
          "abi: the saved-NOS disengage verifies (the kernel stock NOS, reg37 == 5)");
    cap_get_ret = 4;
    CHECK(kh->fir_verify_disengaged(kh->ctx) != 0,
          "abi: a plain saved shape (4) does NOT verify a reg37==5 chip as disengaged");

    /* hygiene: leave the fake ABI idle for any later scenario */
    memset(&fabi, 0, sizeof fabi);
    fabi_status_write();
    unlink(apath);
    unlink(MODDIR "/firchar"); unlink(MODDIR "/iir"); unlink(MODDIR "/dpll");
    unlink(MOD13_JIT); unlink(MOD13_DITH); unlink(MOD13_THD);
}

/* ================= build 207, VER 56 (report §35.2): the rails-down pick
 * park (the device round's finding 1) ===============================
 * The idle device powers the DAC down - every I2C transfer NOACKs, no
 * fresh reg-37 readback line lands (the round's dmesg + the empty fir37).
 * The ratified amendment: a FIR-axis USER pick that fails the rails
 * probe PARKS as the pending intent (the boot seed's exact state) - no
 * mute writes against the dead bus, the row claims the pick, the pick
 * persists, and the edge watcher applies it at the first audio DMA edge.
 * Driven through the TU's own dpsmod_request_fir (the picker's real
 * path) so the arm/exit lifecycle of the re-armable watcher is asserted
 * too. */
static void ver56_fixes_scenario(void)
{
    printf("== 207 VER 56: a FIR pick against DOWN rails parks as the\n"
           "   pending intent (report §35.2, the device round's finding 1) ==\n");
    fake_chip_reset(0);                          /* the idle device: the DAC is unpowered */
    irq_fixture(100);
    unlink(DPSMOD_FIR_SYSFS_ROOT "/fir_status"); /* this scenario rides the LEGACY route */
    khw_ready = 0;
    CHECK(audio_hw_detect() == &audio_hw_legacy_ops,
          "ver56: the legacy route (the ABI node absent)");
    kmem_recreate();
    fir_kmem_gate_clear();
    orig_get = cap_get; cap_get_ret = 0;         /* data33 = the default shape: no adoption noise in the park legs */
    audio_ctx_init(&g_actx, &audio_hw_legacy_ops);
    {
        struct audio_status st;
        char apath[256];
        audio_state_path(apath, sizeof apath);
        unlink(apath);
        unlink(MODDIR "/firchar");                /* the row starts at Standard: absent = 0 */

        /* (1) THE PARK: the picker's real ENTER path against a dead bus */
        unsigned long long tries0 = n_i2c_tries;
        dpsmod_request_fir(4);
        CHECK(g_actx.pending && g_actx.requested.fir == 4 && g_actx.committed.fir == 0,
              "park: the pick IS the pending intent; committed untouched (nothing was verified)");
        CHECK(n_i2c_tries == tries0,
              "park: NO chip writes fired - the mute sequence never ran against the dead bus");
        CHECK(firchar_state() == 4,
              "park: the row claims the pick (the transitional mirror - the boot seed's row rule)");
        CHECK(g_actx.disk.cfg.fir == 4 && g_actx.disk.generation == 1,
              "park: the pick PERSISTED as ONE committed write (a reboot re-parks it)");
        CHECK(g_edge_watcher_on,
              "park: the edge watcher is ARMED for the intent");
        {
            FILE *f = fopen(apath, "r");
            char b[256] = {0};
            size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
            if (f) fclose(f);
            CHECK(n > 0 && strstr(b, "fir=4\n"),
                  "park: audio.conf really holds the parked pick");
        }
        {
            char sp[300], b[1200];
            snprintf(sp, sizeof sp, "%s/runtime/status", DPSMOD_STATE_DIR);
            FILE *f = fopen(sp, "r");
            size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
            if (f) fclose(f);
            b[n] = 0;
            CHECK(n > 0 && strstr(b, "audio_code=pending\n") &&
                  strstr(b, "audio_pending=1\n") &&
                  strstr(b, "audio_desired_fir=4\n") &&
                  strstr(b, "audio_effective_fir=0\n"),
                  "park: runtime/status reports the pending snapshot (the boot-seed shape)");
        }

        /* (2) a DIFFERENT character while still stopped re-parks over the
         * first pick (the owner's exact case: pick again, still nothing) */
        dpsmod_request_fir(2);
        CHECK(g_actx.pending && g_actx.requested.fir == 2 && g_actx.committed.fir == 0,
              "re-park: the newer pick owns the intent");
        CHECK(firchar_state() == 2,
              "re-park: the row follows the newest pick");
        CHECK(g_actx.disk.cfg.fir == 2 && g_actx.disk.generation == 2,
              "re-park: exactly ONE more committed write");

        /* (3) THE EDGE APPLY: the rails come up with the first playback.
         * The watcher thread may win the race with this direct EDGE call
         * or lose it; either way the serialized end state is the same. */
        fake_rails = 1;
        fake_set_ch1(0x30); fake_set_ch2(0x2A);
        irq_fixture(200);                         /* the first audio DMA activity */
        audio_reconcile(&g_actx, AUDIO_EDGE, &st);
        CHECK(st.code == AUDIO_APPLIED && !g_actx.pending && g_actx.committed.fir == 2,
              "edge: the parked pick applied at the first audio edge");
        CHECK(chip[37] == 0x05, "edge: the chip answers ENGAGED (reg37 == 5)");
        CHECK(fake_ram_is(2), "edge: the apply uploaded character 2's words");
        CHECK(chip[20] == 0x30 && chip[21] == 0x2A,
              "edge: the apply restored the volumes (no stuck mute)");
        CHECK(g_actx.disk.cfg.fir == 2 && g_actx.disk.generation == 2,
              "edge: the apply added NO new committed write (the park already persisted the pick)");
        for (int i = 0; i < 3 && g_edge_watcher_on; i++)
            sleep(1);                              /* the watcher's 1 s poll cycle */
        CHECK(!g_edge_watcher_on,
              "watcher: the loop exits once the intent resolves (the mx-guarded flag clear)");

        /* (4) THE REBOOT RE-PARK: the persisted pick survives a restart
         * exactly like a successful pick's saved character */
        fake_chip_reset(0);                        /* power off: the RAM-volatile character is gone */
        {
            int d33 = orig_get ? orig_get(33) : -1;
            CHECK(audio_boot_load_ex(&g_actx, d33, d33 >= 0, 1) == 0,
                  "reboot: the boot seed imports the parked pick");
            CHECK(g_actx.pending && g_actx.requested.fir == 2 && g_actx.committed.fir == 0,
                  "reboot: the parked pick re-parks (the boot seed's FIR-only diff)");
            audio_reconcile(&g_actx, AUDIO_BOOT, &st);
            CHECK(st.code == AUDIO_PENDING && g_actx.pending,
                  "reboot: the boot reconcile leaves the FIR intent for the edge loop (the shipped split)");
        }

        /* (5) a Standard pick against down rails resolves idempotently: it
         * supersedes the pending character and the diff is empty (the
         * chip IS at its power-on Standard; there is nothing to apply) */
        dpsmod_request_fir(0);
        CHECK(!g_actx.pending && g_actx.requested.fir == 0 && g_actx.committed.fir == 0,
              "standard: the disengage pick resolves idempotently (Standard already claims)");
        CHECK(firchar_state() == 0,
              "standard: the row back to Standard");
        CHECK(g_actx.disk.cfg.fir == 0 && g_actx.disk.generation == 3,
              "standard: the resolved intent persisted (ONE more committed write)");
        unlink(apath);
    }

    /* leave the harness's clean state for the batteries below */
    kmem_recreate();
    fir_kmem_gate_clear();
    orig_get = NULL; cap_get_ret = 2;
    unlink(MODDIR "/firchar"); unlink(MODDIR "/iir"); unlink(MODDIR "/dpll");
    unlink(MOD13_JIT); unlink(MOD13_DITH); unlink(MOD13_THD);
}
