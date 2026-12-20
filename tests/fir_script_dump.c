/* fir_script_dump.c — link the REAL fir_write_script out of the mod for
 * the real-shell test (tests/fir_shell_check.py, nix check
 * `checks.fir-shell`).
 *
 * The harness's mini-shell proves the mod's command vocabulary
 * semantically, but the emitted fir.sh text has never run through a real
 * shell: the quoting ("R V" payloads), the $T expansion and the closing
 * `amixer -q cset name='...' V` word-splitting are exactly what this dump
 * makes testable under dash.
 *
 * Build (both MODDIR and TESTNODE are the mod's own #ifndef seams):
 *   zig cc -target x86_64-linux-musl -Os -static -I <mod> \
 *       -DMODDIR='"<work>/firmod"' [-DTESTNODE='"<work>/firmod/node"'] \
 *       fir_script_dump.c -ldl -o dump
 * (omit -DTESTNODE for the production-shape variant: the emitted T= line
 * must carry the real /sys node path).
 *
 * The constructor is a no-op here (its /proc/self/exe gate fails on this
 * binary's name), and the read()/close() interpositions fall through to
 * raw syscalls while real_read/real_close stay NULL - the same shape as
 * the scale harness TU. */
#include "libdpsmod_trace.c"

#include <stdio.h>
#include <sys/stat.h>

/* VER 52: fir_write_script now reads the SAVED Digital Filter shape
 * (data 33) for Standard's closing reconciliation cset - the raw player
 * address default is unmapped in this binary, so provide a stub: the
 * saved shape = 4 (Apodizing -> mixer 4).  The shell check asserts the
 * emitted close sequence (cset 4, then the IIR cave cset 10). */
static int dump_get(int key) { (void)key; return 4; }

int main(void)
{
    orig_get = dump_get;
    mkdir(MODDIR, 0755);
    for (int i = 0; i < FIRCHARN; i++) {
        if (fir_write_script(i) != 0) {
            fprintf(stderr, "fir_write_script(%d) failed\n", i);
            return 1;
        }
        char dst[512];
        snprintf(dst, sizeof dst, MODDIR "/fir_%d.sh", i);
        if (rename(MODDIR "/fir.sh", dst) != 0) {
            perror("rename");
            return 1;
        }
        puts(dst);
    }
    return 0;
}
