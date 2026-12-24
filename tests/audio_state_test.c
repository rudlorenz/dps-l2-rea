/* audio_state_test.c — build 207 Phase 1 step 1: the host unit battery for
 * the pure audio state layer (specs/audio_state_spec.md §1/§3, §8 row 1:
 * "persistence unit tests (crash/corrupt/legacy import) + the factory
 * default contract").
 *
 * Compiles the IMPLEMENTATION into the test TU (audio_state.c is pure,
 * no chip/shell/UI) with DPSMOD_STATE_DIR pointed at a scratch dir.
 * In nix (checks.audio-state) that dir is a fresh $PWD; locally any
 * writable path works.  The state dir is RESET at start: every run
 * boots from a clean tree.
 *
 * build:  zig cc -O1 -I dps-l2/mod/libdpsmod \
 *             -DDPSMOD_STATE_DIR='"/tmp/dps-audio-state-test"' \
 *             tests/audio_state_test.c -o audio_state_test
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

/* the implementation in-TU, with the test's scratch dir */
#include "audio_state.c"

static int n_fail;
#define CHECK(cond, msg) do { \
        if (cond) { printf("  ok   %s\n", msg); } \
        else { printf("  FAIL %s\n", msg); n_fail++; } \
    } while (0)

static int eq_cfg(const struct audio_config *a, const struct audio_config *b)
{
    return a->df_shape == b->df_shape && a->fir == b->fir && a->iir == b->iir &&
           a->dpll == b->dpll && a->jit == b->jit && a->dither == b->dither &&
           a->thd == b->thd;
}

static void write_file(const char *rel, const char *text)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", DPSMOD_STATE_DIR, rel);
    FILE *f = fopen(path, "w");
    if (f) { fputs(text, f); fclose(f); }
}

static void rm_file(const char *rel)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", DPSMOD_STATE_DIR, rel);
    unlink(path);
}

static int file_text_is(const char *rel, const char *want)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", DPSMOD_STATE_DIR, rel);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char buf[512];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    return strcmp(buf, want) == 0;
}

static int file_exists(const char *rel)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", DPSMOD_STATE_DIR, rel);
    struct stat sb;
    return stat(path, &sb) == 0;
}

/* deterministic mtime control for the downgrade-cycle scenarios */
static void set_mtime(const char *rel, long t)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", DPSMOD_STATE_DIR, rel);
    struct timespec ts[2] = { { t, 0 }, { t, 0 } };
    if (utimensat(AT_FDCWD, path, ts, 0) != 0)
        printf("  (note: utimensat %s failed: %s)\n", rel, strerror(errno));
}

/* reset the whole scratch tree: every scenario boots fresh */
static void reset_tree(void)
{
    char cmd[512], sub[512];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", DPSMOD_STATE_DIR);
    if (system(cmd) != 0) { /* best effort; files below also unlinked */ }
    audio_state_test_reset();          /* the process-lifetime latches too */
    mkdir(DPSMOD_STATE_DIR, 0755);
    snprintf(sub, sizeof sub, "%s/state", DPSMOD_STATE_DIR);
    mkdir(sub, 0755);
}

int main(void)
{
    struct audio_state_file st;
    char path[512];
    audio_state_path(path, sizeof path);

    printf("== 1. the absent-file default contract (spec §1; the fresh-boot\n"
           "   assert: DPLL 15, reg13 0xC0 all-off, FIR Standard, stock iir)\n");
    reset_tree();
    CHECK(audio_state_load(&st) == 0, "load over an absent file succeeds");
    struct audio_config def = audio_defaults();
    CHECK(eq_cfg(&st.cfg, &def), "absent -> the documented defaults");
    CHECK(st.generation == 0 && st.schema == AUDIO_SCHEMA, "absent -> generation 0, schema 1");
    CHECK(st.cfg.dpll == 15 && st.cfg.iir == 1 && st.cfg.fir == 0 &&
          st.cfg.df_shape == 0 && !st.cfg.jit && !st.cfg.dither && !st.cfg.thd,
          "the default VALUES (DPLL 15, iir 1 = stock 50 kHz, Standard, all off)");

    printf("== 2. save/load round trip + generation bump (spec §1: one atomic\n"
           "   write per logical change, generation on every committed write)\n");
    struct audio_config picked = { 5, 3, 2, 7, 1, 0, 1 };
    st.cfg = picked;
    CHECK(audio_state_save(&st) == 0, "save succeeds (creates state/audio.conf)");
    CHECK(st.generation == 1, "save bumps generation to 1");
    CHECK(file_exists("state/audio.conf"), "the file lands in state/");
    CHECK(!file_exists("state/audio.conf.tmp"), "no stray .tmp after a clean save");
    struct audio_state_file back;
    CHECK(audio_state_load(&back) == 0 && eq_cfg(&back.cfg, &picked),
          "re-load returns exactly what was saved");
    CHECK(back.generation == 1, "the generation survives the round trip");
    CHECK(audio_state_save(&st) == 0 && st.generation == 2, "second save bumps to 2");
    CHECK(file_text_is("state/audio.conf",
                       "schema=1\ngeneration=2\ndf_shape=5\nfir=3\niir=2\n"
                       "dpll=7\njit=1\ndither=0\nthd=1\n"),
          "the fixed serial format (spec §1, diff-friendly)");

    printf("== 3. per-field clamp/reset on invalid values (ported EXACTLY from\n"
           "   the shipped readers: dpll->15, iir->1, fir->0, df_shape->0)\n");
    reset_tree();
    write_file("state/audio.conf",
               "schema=1\ngeneration=9\ndf_shape=12\nfir=9\niir=7\n"
               "dpll=99\njit=1\ndither=0\nthd=0\n");
    CHECK(audio_state_load(&st) == 0, "load over out-of-range fields succeeds");
    CHECK(st.cfg.df_shape == 0 && st.cfg.fir == 0 && st.cfg.iir == 1 && st.cfg.dpll == 15,
          "out-of-range fields reset to their per-field defaults");
    CHECK(st.generation == 9, "VALID fields (generation) survive the clamp pass");

    printf("== 4. corrupt file: back up once, defaults, one warning (spec §1)\n");
    reset_tree();
    write_file("state/audio.conf", "total garbage\nno schema line here\n");
    CHECK(audio_state_load(&st) == 0, "load over a corrupt file still succeeds");
    CHECK(eq_cfg(&st.cfg, &def), "corrupt -> in-memory defaults");
    CHECK(file_text_is("state/audio.conf.corrupt", "total garbage\nno schema line here\n"),
          "the corrupt original is backed up as audio.conf.corrupt");
    CHECK(!file_exists("state/audio.conf"), "the corrupt live file is gone");

    printf("== 5. schema newer than the reader: in-memory defaults and NEVER\n"
           "   overwritten (spec §1)\n");
    reset_tree();
    write_file("state/audio.conf", "schema=2\ngeneration=1\ndf_shape=3\n");
    CHECK(audio_state_load(&st) == 0 && eq_cfg(&st.cfg, &def),
          "newer schema -> in-memory defaults");
    CHECK(audio_state_save(&st) == -1, "save REFUSES over a newer-schema file");
    CHECK(file_text_is("state/audio.conf", "schema=2\ngeneration=1\ndf_shape=3\n"),
          "the newer-schema file is byte-identical, untouched");

    printf("== 6. the shared atomic-write utility (extracted early)\n");
    reset_tree();
    CHECK(dpsmod_atomic_write(path, "A", 1) == 0, "atomic write to a fresh path");
    CHECK(file_text_is("state/audio.conf", "A"), "content lands whole");
    CHECK(dpsmod_atomic_write(path, "LONGER-B", 8) == 0 &&
          file_text_is("state/audio.conf", "LONGER-B"),
          "the live file is REPLACED (never truncated-in-place, never a torn view)");
    CHECK(!file_exists("state/audio.conf.tmp"), "no .tmp residue");

    printf("== 7. legacy migration: import + verify + archive (spec §1)\n");
    reset_tree();
    write_file("firchar", "3\n");
    write_file("iir", "2\n");
    write_file("dpll", "7\n");
    write_file("jit", "1\n");
    write_file("dith", "5\n");          /* ANY nonzero = on (flag_state) */
    write_file("thd", "0\n");
    CHECK(audio_state_migrate_legacy(&st, 5, 1) == 0, "migrate runs clean");
    struct audio_config want = { 5, 3, 2, 7, 1, 1, 0 };
    CHECK(eq_cfg(&st.cfg, &want),
          "import: firchar 3, iir 2, dpll 7, jit 1, dith 5->1 (flag rule), thd 0, data33 5");
    CHECK(file_exists("state/audio.conf"), "the migrated file exists (verified before archive)");
    CHECK(!file_exists("firchar") && !file_exists("iir") && !file_exists("dpll") &&
          !file_exists("jit") && !file_exists("dith") && !file_exists("thd"),
          "the legacy files moved OUT of the state dir root");
    CHECK(file_exists("state/legacy/firchar") && file_exists("state/legacy/dith"),
          "the legacy files are archived under state/legacy/");
    CHECK(audio_state_migrate_legacy(&st, 0, 0) == 0 && eq_cfg(&st.cfg, &want),
          "migrate is idempotent (second call loads the file, imports nothing)");
    CHECK(file_exists("state/legacy/firchar"), "idempotent call does not touch the archive");

    printf("== 8. migration edges: absent legacy files, data33 rules\n");
    reset_tree();
    CHECK(audio_state_migrate_legacy(&st, 99, 1) == 0,
          "absent legacy files migrate to the documented defaults");
    CHECK(eq_cfg(&st.cfg, &def), "no legacy files -> pure defaults");
    CHECK(st.cfg.df_shape == 0, "out-of-range data33 keeps the df_shape default");
    reset_tree();
    CHECK(audio_state_migrate_legacy(&st, 7, 0) == 0 && st.cfg.df_shape == 0,
          "have_data33=0 (sysdata unavailable) keeps the default");
    reset_tree();
    CHECK(audio_state_migrate_legacy(&st, 7, 1) == 0 && st.cfg.df_shape == 7,
          "data33 7 imports as df_shape 7 (NOS)");

    printf("== 9. failed save: the generation is NOT committed (rollback)\n");
    reset_tree();
    memset(&st, 0, sizeof st);                  /* fresh in-memory boot: the
                                                 * counter is process state, not
                                                 * reset by the absent file */
    st.schema = AUDIO_SCHEMA;
    CHECK(audio_state_save(&st) == 0 && st.generation == 1, "baseline save");
    char ro[512];
    snprintf(ro, sizeof ro, "%s/state", DPSMOD_STATE_DIR);
    CHECK(chmod(ro, 0500) == 0, "make the state dir read-only");
    errno = 0;
    CHECK(audio_state_save(&st) == -1, "save into a read-only dir fails");
    CHECK(st.generation == 1, "the failed save rolls the generation counter back");
    CHECK(chmod(ro, 0755) == 0, "restore");
    CHECK(audio_state_load(&back) == 0 && back.generation == 1,
          "the on-disk generation still reflects only committed writes");

    printf("== 10. display resolution (spec §3/§5: labels derive ONLY here)\n");
    struct audio_config cfg = { 4, 3, 1, 15, 0, 0, 0 };
    struct audio_config same = cfg;
    struct audio_config want2 = { 7, 0, 1, 15, 0, 0, 0 };
    struct audio_observed obs = { .engaged = 3, .shape_bits = -1, .table_unverified = 0 };

    struct audio_display d = audio_display_resolve(&cfg, NULL, &obs);
    CHECK(d.fir == 3 && d.df_shape == 4 && !d.pending && !d.unverified,
          "engaged personality 3 verified: fir axis wins, no flags");
    d = audio_display_resolve(&cfg, &same, &obs);
    CHECK(!d.pending, "requested == committed: no pending marker");

    struct audio_observed contra = { .engaged = 0, .shape_bits = -1, .table_unverified = 0 };    /* verified Standard */
    d = audio_display_resolve(&cfg, &want2, &contra);
    CHECK(d.fir == 0 && d.unverified,
          "a verified contradiction degrades to the OBSERVED state, marked unverified");
    CHECK(d.pending, "the unapplied request still shows the pending marker");

    struct audio_config std = { 7, 0, 1, 15, 0, 0, 0 };
    struct audio_observed std_obs = { .engaged = 0, .shape_bits = -1, .table_unverified = 0 };
    d = audio_display_resolve(&std, NULL, &std_obs);
    CHECK(d.fir == 0 && d.df_shape == 7 && !d.unverified,
          "fir==0 -> df_shape applies, incl. 7 = stock NOS");

    struct audio_observed unv = { .engaged = -1, .shape_bits = -1, .table_unverified = 0 };
    d = audio_display_resolve(&cfg, NULL, &unv);
    CHECK(d.unverified, "an unknown observation marks the view unverified");

    struct audio_observed tv = { .engaged = 3, .shape_bits = -1, .table_unverified = 1 };
    d = audio_display_resolve(&cfg, NULL, &tv);
    CHECK(d.fir == 3 && d.unverified,
          "table-unverified (the legacy backend residual) marks the view");

    d = audio_display_resolve(&cfg, NULL, NULL);
    CHECK(d.fir == 3 && !d.unverified,
          "obs==NULL trusts the committed config (the reconciler always passes one)");

    printf("== 11. the DOWNGRADE cycle (owner decision §15.4: one-way archive\n"
           "   + the recency re-import - a downgrade-era re-pick is never lost)\n");
    reset_tree();
    {
        /* the first 207 boot: migrate + archive */
        write_file("firchar", "3\n");
        write_file("iir", "2\n");
        write_file("dpll", "7\n");
        write_file("jit", "1\n");
        write_file("dith", "5\n");
        write_file("thd", "0\n");
        CHECK(audio_state_migrate_legacy(&st, 5, 1) == 0, "cycle: the first migration imports");
        CHECK(st.generation == 1, "cycle: the first migration is committed write 1");

        /* the DOWNGRADE: the old firmware runs on the archived-away
         * files (absent = its documented defaults - the fresh-boot
         * contract), the user re-picks the FIR character */
        set_mtime("state/audio.conf", (long)time(NULL) - 100);
        write_file("firchar", "6\n");            /* the downgrade-era re-pick */

        /* the SECOND 207 boot: audio.conf exists, but firchar is NEWER */
        CHECK(audio_state_migrate_legacy(&st, -1, 0) == 0,
              "cycle: the re-upgrade boot migrates clean");
        CHECK(st.cfg.fir == 6,
              "cycle: the DOWNGRADE-ERA re-pick is re-imported (never silently lost)");
        CHECK(st.cfg.iir == 2 && st.cfg.dpll == 7 && st.cfg.jit == 1 &&
              st.cfg.dither == 1 && st.cfg.thd == 0,
              "cycle: the fields the downgrade never touched keep the conf's values");
        CHECK(st.cfg.df_shape == 5,
              "cycle: the conf's df_shape survives a data33-unavailable re-import");
        CHECK(st.generation == 2,
              "cycle: the generation counter CONTINUES across the re-import (monotonic)");
        CHECK(!file_exists("firchar") && file_exists("state/legacy/firchar"),
              "cycle: the re-picked file is archived again (one-way)");
        CHECK(file_text_is("state/legacy/firchar", "6\n"),
              "cycle: the archived copy holds the NEW pick");

        /* an OLDER leftover legacy file never wins over the conf */
        long now = (long)time(NULL);
        set_mtime("state/audio.conf", now);
        write_file("iir", "0\n");
        set_mtime("iir", now - 200);
        CHECK(audio_state_migrate_legacy(&st, -1, 0) == 0 && st.cfg.iir == 2,
              "cycle: a legacy file OLDER than the last commit is ignored (conf wins)");
        CHECK(st.generation == 2,
              "cycle: nothing to import -> no write, no generation bump");

        /* idempotent after the cycle */
        CHECK(audio_state_migrate_legacy(&st, -1, 0) == 0 && st.cfg.fir == 6 &&
              st.generation == 2,
              "cycle: a settled tree stays settled (idempotent)");
    }

    if (n_fail) {
        printf("== %d AUDIO STATE CHECK(S) FAILED ==\n", n_fail);
        return 1;
    }
    printf("ALL AUDIO STATE CHECKS PASSED (%s)\n", DPSMOD_STATE_DIR);
    return 0;
}
