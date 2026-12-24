/* audio_reconcile_test.c — build 207 Phase 1 step 2: the §5 failure-
 * commit matrix against an in-memory fake backend
 * (specs/audio_state_spec.md §5, §8 rows 2-4: the transition/failure
 * matrix, boot budget, refusals, adoptions, restart coherence).
 *
 * The fake models the SHIPPED sequence semantics (fir_kmem_route /
 * fir_apply_only / fir_failed_reconcile):
 *   - fir_apply_seq(0..6): the identity-gated table swap + the cave
 *     cset as ONE unit.  Failure taxonomy: -1 = REFUSED (the identity
 *     gate / an unwritable script - NOTHING ran); -2 = RAN BUT FAILED
 *     (the cave cset ran and cleared the cache shape bits to 000 even
 *     though it NACKed - the §29.13 residual: the new table may sit
 *     uploaded behind reg37==5 while the PREVIOUS character stays
 *     engaged).
 *   - Standard close (which == 0): the raw reg37<-0 + the saved shape +
 *     the volume restore; a failed close never disengaged (the character
 *     survives it - the shipped "failed Standard pick keeps the
 *     character").
 *   - "blind" = verify-inconclusive: reg37 reads, identity does not
 *     confirm.  "unreachable" = rails down: no readback at all.
 *
 * build:  zig cc -O1 -I dps-l2/mod/libdpsmod -DDPSMOD_TEST \
 *             -DDPSMOD_STATE_DIR='"/tmp/dps-audio-reconcile-test"' \
 *             tests/audio_reconcile_test.c -o audio_reconcile_test
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "audio_state.c"
#include "audio_reconcile.c"

static int n_fail;
#define CHECK(cond, msg) do { \
        if (cond) { printf("  ok   %s\n", msg); } \
        else { printf("  FAIL %s\n", msg); n_fail++; } \
    } while (0)

/* ---------------- the fake chip + backend ---------------- */

enum fake_op {
    OP_NONE = 0, OP_TABLE, OP_ENGAGE, OP_DISENGAGE,
    OP_DF, OP_IIR, OP_DPLL, OP_REG13,
};

struct fake_chip {
    /* the model chip */
    int engaged;          /* 0 = Standard, 1..6 */
    int reg37;            /* 5 / 0 */
    int shape_bits;       /* reg-7 [7:5] */
    int table;            /* the uploaded coefficient table id */
    int iir, dpll, reg13;
    int data33;
    /* injection */
    int fail_op, fail_left;
    int blind;            /* verify-inconclusive mode */
    int unreachable;      /* rails down: no readback at all */
    /* recording */
    int n_vol_restore, n_df_close, n_seq;
    int n_boot_iir, n_boot_df;      /* the boot-only routes (the ratified (a) assert) */
};

static struct fake_chip FC;

static void fake_reset(void) { memset(&FC, 0, sizeof FC); }

static int fake_fails(enum fake_op op)
{
    if (FC.fail_op == (int)op && FC.fail_left > 0) {
        FC.fail_left--;
        return 1;
    }
    return 0;
}

static int fb_volume_restore(void *ctx)
{
    (void)ctx;
    FC.n_vol_restore++;
    return 0;
}

static int fb_fir_seq(void *ctx, int which)
{
    (void)ctx;
    FC.n_seq++;
    if (which != 0) {
        /* the personality engage: the identity-gated swap, then the cset */
        if (fake_fails(OP_TABLE)) return -1;    /* refused: nothing ran */
        FC.table = which;                       /* the swap landed */
        if (fake_fails(OP_ENGAGE)) {
            /* the cset RAN but failed: the cache shape bits are cleared
             * to 000 (EVEN on NACK), the PREVIOUS engagement survives,
             * the new table sits behind reg37==5 (the residual) */
            FC.shape_bits = 0;
            return -2;
        }
        FC.engaged = which;
        FC.reg37 = 5;
        FC.shape_bits = 0;
        return 0;
    }
    /* the Standard close: raw reg37<-0 + the saved shape + the volumes */
    if (fake_fails(OP_DISENGAGE)) {
        FC.shape_bits = 0;                     /* the cset cleared the bits;
                                                * the character never
                                                * disengaged */
        return -2;
    }
    FC.engaged = 0;
    FC.reg37 = (FC.data33 == 7) ? 5 : 0;        /* saved-NOS: the kernel cave
                                                 * re-engages the unity NOS */
    FC.shape_bits = (FC.data33 & 7) << 5;       /* the saved shape close */
    return 0;
}

static int fb_verify_engaged(void *ctx, int which)
{
    (void)ctx;
    if (FC.blind) return 1;
    return (FC.reg37 == 5 && FC.engaged == which) ? 0 : -1;
}

static int fb_verify_disengaged(void *ctx)
{
    (void)ctx;
    if (FC.blind) return 1;
    /* the saved==7 exception lives in the backend: Standard-with-saved-NOS
     * legitimately ends with the kernel NOS engaged */
    if (FC.data33 == 7 && FC.reg37 == 5) return 0;
    return FC.reg37 == 0 ? 0 : -1;
}

static int fb_df_shape_close(void *ctx)
{
    (void)ctx;
    FC.n_df_close++;
    FC.shape_bits = (FC.data33 & 7) << 5;       /* the saved shape re-assert */
    return 0;
}

static int fb_df(void *ctx, int shape)
{
    (void)ctx;
    if (fake_fails(OP_DF)) return -1;
    if (shape == 7) {
        /* NOS rides the kernel cave: the unity table engages (the
         * personality axis is off, reg37 = 5 - Standard-with-saved-NOS) */
        FC.engaged = 0; FC.reg37 = 5; FC.shape_bits = 0; FC.table = 0;
    } else {
        /* the stock shape path: the kernel's restore branch DISENGAGES
         * any custom personality as a side effect (fir_personality_spec
         * §5 - the shipped filt_apply coherence) */
        FC.engaged = 0; FC.reg37 = 0;
        FC.shape_bits = (shape & 7) << 5;
    }
    return 0;
}

static int fb_iir(void *ctx, int v)   { (void)ctx; if (fake_fails(OP_IIR)) return -1; FC.iir = v; return 0; }
static int fb_dpll(void *ctx, int v)  { (void)ctx; if (fake_fails(OP_DPLL)) return -1; FC.dpll = v; return 0; }
static int fb_reg13(void *ctx, int b) { (void)ctx; if (fake_fails(OP_REG13)) return -1; FC.reg13 = b; return 0; }

/* the boot-only routes (audio_hw.h): the shipped t+6 assert's exact
 * mechanisms, kept separate from the row ops - the reg-7 MERGE for IIR
 * and the RAW saved-shape cset for DF (not the picker's filt_apply). */
static int fb_boot_iir_merge(void *ctx, int v)
{ (void)ctx; FC.n_boot_iir++; FC.iir = v; return 0; }
static int fb_boot_df_cset(void *ctx, int shape)
{
    (void)ctx;
    if (shape < 0 || shape > 7) return -1;
    FC.n_boot_df++;
    FC.shape_bits = (shape & 7) << 5;      /* the raw cset folds the cache bits */
    FC.engaged = 0; FC.reg37 = (shape == 7) ? 5 : 0;   /* NOS: the cave; stock: disengage */
    return 0;
}

static int fb_read_observed(void *ctx, struct audio_observed *obs)
{
    (void)ctx;
    memset(obs, 0, sizeof *obs);
    if (FC.unreachable) {
        obs->engaged = -1; obs->reg37 = -1; obs->shape_bits = -1;
        obs->table_unverified = 1;
        return 0;
    }
    if (FC.reg37 == 5) {
        obs->reg37 = 5;
        if (FC.table == FC.engaged && !FC.blind) {
            obs->engaged = FC.engaged;             /* identity coherent */
        } else {
            obs->engaged = -1;                     /* legacy CANNOT name the
                                                    * table behind reg37 (the
                                                    * §29.13 residual) */
            obs->table_unverified = 1;
        }
    } else if (FC.reg37 == 0) {
        obs->engaged = 0;
        obs->reg37 = 0;
    } else {
        obs->engaged = -1;
        obs->reg37 = -1;
    }
    obs->shape_bits = FC.shape_bits;
    return 0;
}

static int fb_data33_get(void *ctx) { (void)ctx; return FC.data33; }
static int fb_data33_set(void *ctx, int v) { (void)ctx; FC.data33 = v; return 0; }

static struct audio_hw_ops FAKE = {
    .ctx = NULL,
    .volume_restore = fb_volume_restore,
    .fir_apply_seq = fb_fir_seq,
    .fir_verify_engaged = fb_verify_engaged,
    .fir_verify_disengaged = fb_verify_disengaged,
    .df_shape_close = fb_df_shape_close,
    .apply_df_shape = fb_df, .apply_iir = fb_iir, .apply_dpll = fb_dpll,
    .apply_reg13 = fb_reg13,
    .read_observed = fb_read_observed,
    .boot_iir_merge = fb_boot_iir_merge, .boot_df_cset = fb_boot_df_cset,
    .data33_get = fb_data33_get, .data33_set = fb_data33_set,
};

static void ctx_reset(void)
{
    char cmd[512], sub[512];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", DPSMOD_STATE_DIR);
    if (system(cmd) != 0) {}
    audio_state_test_reset();
    mkdir(DPSMOD_STATE_DIR, 0755);
    snprintf(sub, sizeof sub, "%s/state", DPSMOD_STATE_DIR);
    mkdir(sub, 0755);
    fake_reset();
}

/* put the ctx in a committed engaged state with NO failure */
static void prime_engaged(struct audio_ctx *c, int prev)
{
    struct audio_change ch = { AUDIO_CH_FIR, prev, 0, 0, 0, 0 };
    struct audio_status st;
    if (audio_request(c, &ch, AUDIO_USER, &st) != 0 || st.code != AUDIO_APPLIED) {
        printf("  FAIL prime: could not engage %d (code %d)\n", prev, st.code);
        n_fail++;
    }
    FC.fail_op = OP_NONE; FC.fail_left = 0;
    FC.blind = 0; FC.unreachable = 0;
    FC.n_vol_restore = FC.n_df_close = 0;
    FC.n_boot_iir = FC.n_boot_df = 0;
}

/* an FIR-only request (a compound literal: addressable) */
#define FIR_REQ(fir) (&(struct audio_change){ AUDIO_CH_FIR, (fir), 0, 0, 0, 0 })

int main(void)
{
    struct audio_ctx c;
    struct audio_status st;

    printf("== A. the happy paths: every target engages, verifies, commits\n");
    for (int target = 0; target <= 6; target++) {
        ctx_reset();
        audio_ctx_init(&c, &FAKE);
        char msg[96];
        int rc = audio_request(&c, FIR_REQ(target), AUDIO_USER, &st);
        snprintf(msg, sizeof msg, "fir pick %d applies", target);
        CHECK(rc == 0 && st.code == AUDIO_APPLIED && c.committed.fir == target, msg);
        snprintf(msg, sizeof msg, "fir pick %d: chip engaged + display agrees",
                 target);
        CHECK(c.observed.reg37 == (target ? 5 : 0) && st.disp.fir == target &&
              !st.disp.unverified, msg);
    }

    printf("== B. §5 row 1: a failed pick from an ENGAGED prev keeps prev\n"
           "   (-2: the cset ran - the new table sits behind reg37==5, the\n"
           "   identity degraded, the VOLUME cave restores, NOT the shape\n"
           "   close, no extra persisted write)\n");
    for (int prev = 1; prev <= 6; prev++) {
        for (int target = 1; target <= 6; target++) {
            if (target == prev) continue;
            ctx_reset();
            audio_ctx_init(&c, &FAKE);
            prime_engaged(&c, prev);
            uint32_t gen0 = c.disk.generation;
            FC.fail_op = OP_ENGAGE; FC.fail_left = 1;
            audio_request(&c, FIR_REQ(target), AUDIO_USER, &st);
            char msg[96];
            snprintf(msg, sizeof msg, "prev %d -> %d ran-but-failed: KEPT_PREV",
                     prev, target);
            CHECK(st.code == AUDIO_KEPT_PREV && c.committed.fir == prev, msg);
            snprintf(msg, sizeof msg, "prev %d -> %d: the volume cave ran "
                     "(never the shape close), identity degraded",
                     prev, target);
            CHECK(FC.n_vol_restore == 1 && FC.n_df_close == 0 &&
                  c.observed.engaged == -1 && c.observed.table_unverified &&
                  FC.reg37 == 5 && FC.shape_bits == 0, msg);
            snprintf(msg, sizeof msg, "prev %d -> %d: no logical change, no "
                     "generation bump (one write per LOGICAL change)",
                     prev, target);
            CHECK(c.disk.generation == gen0, msg);
        }
    }

    printf("== C. a REFUSED sequence (the identity gate): nothing ran,\n"
           "   the committed state stands, a boot retry skips\n");
    for (int prev = 1; prev <= 6; prev++) {
        ctx_reset();
        audio_ctx_init(&c, &FAKE);
        prime_engaged(&c, prev);
        int seq0 = FC.n_seq, vol0 = FC.n_vol_restore, dfc0 = FC.n_df_close;
        FC.fail_op = OP_TABLE; FC.fail_left = 1;
        audio_request(&c, FIR_REQ(prev == 6 ? 1 : prev + 1), AUDIO_USER, &st);
        char msg[96];
        snprintf(msg, sizeof msg, "prev %d gate refuses: REFUSED, nothing ran",
                 prev);
        CHECK(st.code == AUDIO_REFUSED && c.committed.fir == prev &&
              FC.n_seq == seq0 + 1 && FC.n_vol_restore == vol0 &&
              FC.n_df_close == dfc0, msg);
    }

    printf("== D. rails down after a failed cset (neither verifies): the\n"
           "   VER-53 rollback - the prev claim + the shape close, degraded\n");
    ctx_reset();
    audio_ctx_init(&c, &FAKE);
    prime_engaged(&c, 4);
    FC.fail_op = OP_ENGAGE; FC.fail_left = 1;
    FC.unreachable = 1;               /* the chip went dark mid-apply */
    audio_request(&c, FIR_REQ(2), AUDIO_USER, &st);
    CHECK(st.code == AUDIO_UNVERIFIED && c.committed.fir == 4 &&
          c.observed.reg37 == -1 && FC.n_df_close == 1,
          "unreachable chip: the prev claim + the saved-shape close, degraded");

    printf("== D2. verify inconclusive (blind): reg37 reads, identity does\n"
           "   not confirm - the prev claim, degraded\n");
    ctx_reset();
    audio_ctx_init(&c, &FAKE);
    prime_engaged(&c, 4);
    FC.fail_op = OP_ENGAGE; FC.fail_left = 1;
    FC.blind = 1;
    audio_request(&c, FIR_REQ(2), AUDIO_USER, &st);
    CHECK(st.code == AUDIO_KEPT_PREV && c.committed.fir == 4 &&
          c.observed.table_unverified && FC.n_vol_restore == 1,
          "inconclusive verify from engaged prev: the prev claim, degraded");

    printf("== E. a failed pick from STANDARD (prev==0): the chip verified\n"
           "   at reg37==0 - Standard + the saved-shape close\n");
    for (int target = 1; target <= 6; target++) {
        ctx_reset();
        audio_ctx_init(&c, &FAKE);
        FC.fail_op = OP_ENGAGE; FC.fail_left = 1;
        audio_request(&c, FIR_REQ(target), AUDIO_USER, &st);
        char msg[96];
        snprintf(msg, sizeof msg, "0 -> %d ran-but-failed: verified Standard",
                 target);
        CHECK(st.code == AUDIO_STANDARD && c.committed.fir == 0 &&
              FC.reg37 == 0 && FC.n_df_close == 1, msg);
    }

    printf("== F. the Standard close: a failed close KEEPS the character\n"
           "   (it never disengaged - the shipped rule); a verified close\n"
           "   commits Standard (§5 rows 4/5)\n");
    for (int prev = 1; prev <= 6; prev++) {
        ctx_reset();
        audio_ctx_init(&c, &FAKE);
        prime_engaged(&c, prev);
        FC.fail_op = OP_DISENGAGE; FC.fail_left = 1;
        audio_request(&c, FIR_REQ(0), AUDIO_USER, &st);
        char msg[96];
        snprintf(msg, sizeof msg, "prev %d -> Standard, close failed: the "
                 "character KEPT (never disengaged)", prev);
        CHECK(st.code == AUDIO_KEPT_PREV && c.committed.fir == prev &&
              FC.reg37 == 5 && FC.n_vol_restore == 1, msg);
    }
    for (int prev = 1; prev <= 6; prev++) {
        ctx_reset();
        audio_ctx_init(&c, &FAKE);
        prime_engaged(&c, prev);
        audio_request(&c, FIR_REQ(0), AUDIO_USER, &st);
        char msg[96];
        snprintf(msg, sizeof msg, "prev %d -> Standard, verified: APPLIED", prev);
        CHECK(st.code == AUDIO_APPLIED && c.committed.fir == 0 && FC.reg37 == 0, msg);
    }
    {
        /* the saved==7 exception: Standard-with-saved-NOS legitimately
         * ends with reg37==5 (the kernel NOS engaged) */
        ctx_reset();
        audio_ctx_init(&c, &FAKE);
        prime_engaged(&c, 3);
        FC.data33 = 7;
        audio_request(&c, FIR_REQ(0), AUDIO_USER, &st);
        CHECK(st.code == AUDIO_APPLIED && c.committed.fir == 0 &&
              FC.reg37 == 5,
              "Standard-with-saved-NOS: the close verifies at reg37==5 "
              "(the backend's saved==7 exception)");
    }

    printf("== G. DF picks: write-through data33, commit on success only\n");
    ctx_reset();
    audio_ctx_init(&c, &FAKE);
    audio_request(&c, &(struct audio_change){ AUDIO_CH_DF_SHAPE, 0, 5, 0, 0, 0 },
                  AUDIO_USER, &st);
    CHECK(st.code == AUDIO_APPLIED && c.committed.df_shape == 5 &&
          FC.data33 == 5 && FC.shape_bits == (5 << 5),
          "a DF pick applies, writes data33, mirrors the shape");
    ctx_reset();
    audio_ctx_init(&c, &FAKE);
    prime_engaged(&c, 3);
    audio_request(&c, &(struct audio_change){ AUDIO_CH_DF_SHAPE, 0, 5, 0, 0, 0 },
                  AUDIO_USER, &st);
    CHECK(st.code == AUDIO_APPLIED && c.committed.df_shape == 5 &&
          c.committed.fir == 0 && !st.disp.unverified,
          "a DF pick while a character is engaged clears the FIR axis (the "
          "cross-row coherence: the kernel's restore branch disengaged the "
          "personality; the row goes back to Standard)");
    ctx_reset();
    audio_ctx_init(&c, &FAKE);
    FC.fail_op = OP_DF; FC.fail_left = 1;
    audio_request(&c, &(struct audio_change){ AUDIO_CH_DF_SHAPE, 0, 3, 0, 0, 0 },
                  AUDIO_USER, &st);
    CHECK(st.code == AUDIO_STANDARD && c.committed.df_shape == 0 && FC.data33 == 0,
          "a failed DF cset claims neither the shape nor data33 (row 4)");

    printf("== H. the rows commit only after a successful apply (VER-54);\n"
           "   combined picks carry the second axis after the first lands\n");
    ctx_reset();
    audio_ctx_init(&c, &FAKE);
    audio_request(&c, &(struct audio_change){ AUDIO_CH_IIR | AUDIO_CH_DPLL, 0, 0, 2, 7, 0 },
                  AUDIO_USER, &st);
    CHECK(st.code == AUDIO_APPLIED && c.committed.iir == 2 && c.committed.dpll == 7,
          "iir+dpll apply and commit together");
    ctx_reset();
    audio_ctx_init(&c, &FAKE);
    FC.fail_op = OP_DPLL; FC.fail_left = 1;
    audio_request(&c, &(struct audio_change){ AUDIO_CH_IIR | AUDIO_CH_DPLL, 0, 0, 2, 7, 0 },
                  AUDIO_USER, &st);
    CHECK(st.code == AUDIO_UNVERIFIED && c.committed.iir == 2 && c.committed.dpll == 15,
          "a failed dpll commits only the SUCCEEDED field (iir), degraded");
    ctx_reset();
    audio_ctx_init(&c, &FAKE);
    audio_request(&c, &(struct audio_change){ AUDIO_CH_REG13, 0, 0, 0, 0, 0xE0 },
                  AUDIO_USER, &st);
    CHECK(st.code == AUDIO_APPLIED && c.committed.jit == 1 &&
          c.committed.dither == 0 && c.committed.thd == 0 && FC.reg13 == 0xE0,
          "reg13: byte 0xE0 decodes as jit on, dither off, THD off");
    ctx_reset();
    audio_ctx_init(&c, &FAKE);
    audio_request(&c, &(struct audio_change){ AUDIO_CH_FIR | AUDIO_CH_DPLL, 5, 0, 0, 9, 0 },
                  AUDIO_USER, &st);
    CHECK(st.code == AUDIO_APPLIED && c.committed.fir == 5 && c.committed.dpll == 9,
          "a combined FIR+dpll pick commits BOTH axes");
    ctx_reset();
    audio_ctx_init(&c, &FAKE);
    prime_engaged(&c, 3);
    FC.fail_op = OP_ENGAGE; FC.fail_left = 1;
    audio_request(&c, &(struct audio_change){ AUDIO_CH_FIR | AUDIO_CH_DPLL, 5, 0, 0, 9, 0 },
                  AUDIO_USER, &st);
    CHECK(st.code == AUDIO_KEPT_PREV && c.committed.fir == 3 &&
          c.committed.dpll == 15,
          "a failed FIR axis ends the transaction: the dpll row is NOT "
          "applied over the reconcile (§5)");

    printf("== I. the boot: intent from disk, retries on edges, refusals\n"
           "   skip, the budget, the mid-window pick, the t+6 data33\n");
    ctx_reset();
    {
        /* saved state via legacy files (the migration path): fir 3 */
        char p[512];
        FILE *f;
        snprintf(p, sizeof p, "%s/firchar", DPSMOD_STATE_DIR);
        if ((f = fopen(p, "w"))) { fputs("3\n", f); fclose(f); }
        audio_ctx_init(&c, &FAKE);
        CHECK(audio_boot_load(&c, 4, 1) == 0, "boot: legacy migration loads");
        CHECK(c.requested.fir == 3 && c.committed.fir == 0 && c.pending,
              "boot: requested=fir 3 (from legacy), the power-on committed fir=0, pending");
        CHECK(c.requested.df_shape == 4 && c.committed.df_shape == 4,
              "boot: data33 4 owns df_shape - requested AND the boot committed view (the rows' claim)");
        /* a failing edge retry: reconciled to the verified Standard, the
         * SAVED INTENT SURVIVES on disk, the budget consumes */
        FC.fail_op = OP_ENGAGE; FC.fail_left = 1000;
        audio_reconcile(&c, AUDIO_EDGE, &st);
        CHECK(st.code == AUDIO_PENDING && st.disp.pending && c.pending &&
              c.retries == 1,
              "edge 1: reconciled-to-Standard, intent pending, budget consumed");
        CHECK(c.disk.cfg.fir == 3,
              "the failed retry does NOT destroy the saved intent on disk");
        /* a REFUSAL skips: no budget consumption */
        FC.fail_op = OP_TABLE; FC.fail_left = 1000;
        unsigned r0 = c.retries;
        audio_reconcile(&c, AUDIO_EDGE, &st);
        CHECK(st.code == AUDIO_PENDING && c.retries == r0 && c.pending,
              "a refused edge retry SKIPS (the gated saved-NOS rule): "
              "no budget consumption");
        /* a mid-window USER pick supersedes: adopted, budget reset */
        FC.fail_op = OP_NONE; FC.fail_left = 0;
        audio_request(&c, FIR_REQ(6), AUDIO_USER, &st);
        CHECK(st.code == AUDIO_APPLIED && c.committed.fir == 6,
              "the mid-window pick applies");
        audio_reconcile(&c, AUDIO_EDGE, &st);
        CHECK(!c.pending && c.retries == 0 && c.committed.fir == 6 &&
              c.disk.cfg.fir == 6,
              "the superseded boot intent is dropped; the pick persisted; "
              "the budget reset on adopt");
    }
    ctx_reset();
    {
        audio_ctx_init(&c, &FAKE);
        audio_boot_load(&c, -1, 0);               /* no data33 available */
        c.requested.fir = 2; c.pending = 1;       /* direct intent injection */
        FC.fail_op = OP_ENGAGE; FC.fail_left = 1000;
        for (int i = 1; i <= AUDIO_RETRY_MAX - 1; i++)
            audio_reconcile(&c, AUDIO_EDGE, &st);
        CHECK(st.code == AUDIO_PENDING && c.retries == AUDIO_RETRY_MAX - 1,
              "the budget fills to the edge of exhaustion");
        audio_reconcile(&c, AUDIO_EDGE, &st);
        CHECK(st.code == AUDIO_GAVE_UP && !c.pending && c.retries == 0,
              "budget exhausted: GAVE_UP, intent cleared, budget reset");
        CHECK(c.committed.fir == 0 && FC.reg37 == 0 && c.disk.cfg.fir == 0,
              "the give-up persists the verified Standard (row back to "
              "Standard, intent abandoned)");
    }
    ctx_reset();
    {
        /* the t+6 data33 adoption: the player store moves mid-window */
        audio_ctx_init(&c, &FAKE);
        c.pending = 1; c.requested.df_shape = 0;
        FC.data33 = 6;                            /* the user picked DF 6 via
                                                   * the player store */
        audio_reconcile(&c, AUDIO_BOOT, &st);
        CHECK(c.requested.df_shape == 6 && c.committed.df_shape == 6 &&
              c.retries == 0 && st.disp.df_shape == 6,
              "the t+6 re-read adopts the moved data33 AS TRUTH (both sides, diff = 0), budget reset");
    }

    printf("== I2. the RATIFIED boot (§5 2026-12-22): the unconditional assert + the DF guards ==\n");
    ctx_reset();
    {
        /* the transitional load (what 207 ships): nothing saved, nothing
         * archived - audio.conf appears only at the first commit */
        audio_ctx_init(&c, &FAKE);
        CHECK(audio_boot_load_ex(&c, -1, 0, 1) == 0,
              "boot: the transitional import from EMPTY state");
        CHECK(!c.pending && c.committed.iir == 1 && c.committed.dpll == 15,
              "boot: absent files import as the displayed defaults, nothing pending");
        CHECK(c.committed.fir == 0,
              "boot: the power-on committed FIR is Standard (a personality is RAM-volatile)");
        char apath[256];
        audio_state_path(apath, sizeof apath);
        CHECK(access(apath, F_OK) != 0,
              "boot: the transitional import saves NOTHING (the §15.4 ordering - no archive before Phase 7)");
        /* the fresh-boot contract (ratified (a)): NO state files at all
         * and the rows STILL assert - the shipped kernels' A2l power-on
         * cache (reg12 0x1A, reg13 0xE0, hunk 9) is not the displayed
         * defaults, so the boot corrects the chip unconditionally */
        FC.data33 = -1;                    /* the sysdata read unavailable */
        audio_reconcile(&c, AUDIO_BOOT, &st);
        CHECK(st.code == AUDIO_APPLIED, "the fresh-boot assert applied");
        CHECK(FC.n_boot_iir == 1 && FC.iir == 1 && FC.dpll == 15 && FC.reg13 == 0xC0,
              "the fresh boot ASSERTED the default rows unconditionally (the A2l correction)");
        CHECK(FC.n_boot_df == 0, "the fresh boot: an unavailable sysdata read -> the saved-shape cset skipped");
        CHECK(access(apath, F_OK) != 0,
              "the boot assert commits NOTHING (persist=0: the rows already claim the values)");
        /* a VALID player sysdata (its own saved default 0) IS cset - the
         * shipped boot cset the saved filter unconditionally when in
         * range; only unavailable/out-of-range skips */
        FC.data33 = 0; FC.n_boot_df = 0;
        audio_reconcile(&c, AUDIO_BOOT, &st);
        CHECK(FC.n_boot_df == 1 && FC.shape_bits == 0,
              "a valid sysdata 0: the boot cset the saved shape (unconditional, in range)");
        FC.data33 = 9; FC.n_boot_df = 0;   /* out of range */
        audio_reconcile(&c, AUDIO_BOOT, &st);
        CHECK(FC.n_boot_df == 0, "an out-of-range sysdata: the cset skipped (the rows still assert)");
    }
    ctx_reset();
    {
        /* the saved row values are what assert */
        char p[512];
        FILE *f;
        snprintf(p, sizeof p, "%s/iir", DPSMOD_STATE_DIR);
        if ((f = fopen(p, "w"))) { fputs("2\n", f); fclose(f); }
        snprintf(p, sizeof p, "%s/dpll", DPSMOD_STATE_DIR);
        if ((f = fopen(p, "w"))) { fputs("5\n", f); fclose(f); }
        audio_ctx_init(&c, &FAKE);
        CHECK(audio_boot_load_ex(&c, -1, 0, 1) == 0, "boot: the saved-row import");
        audio_reconcile(&c, AUDIO_BOOT, &st);
        CHECK(FC.iir == 2 && FC.dpll == 5,
              "the boot asserts the SAVED row values (iir 2, dpll 5)");
        CHECK(st.code == AUDIO_APPLIED && !c.pending,
              "no saved character: nothing pending after the assert");
    }
    ctx_reset();
    {
        /* the DF cset: a valid data33 + no live character */
        FC.data33 = 3;
        audio_ctx_init(&c, &FAKE);
        audio_boot_load_ex(&c, 3, 1, 1);
        audio_reconcile(&c, AUDIO_BOOT, &st);
        CHECK(FC.n_boot_df == 1 && FC.shape_bits == (3 << 5),
              "the boot cset the saved DF shape (data33 3, the raw cset route)");
    }
    ctx_reset();
    {
        /* F8: an early pick (a live character) skips the saved-shape cset */
        FC.data33 = 3;
        audio_ctx_init(&c, &FAKE);
        audio_boot_load_ex(&c, 3, 1, 1);
        audio_request(&c, FIR_REQ(5), AUDIO_USER, &st);   /* the early pick */
        FC.n_boot_df = 0;
        audio_reconcile(&c, AUDIO_BOOT, &st);
        CHECK(FC.n_boot_df == 0,
              "F8: a live early FIR pick skips the boot saved-shape cset (the pick owns the chip)");
        CHECK(st.code == AUDIO_APPLIED && c.committed.fir == 5,
              "the boot reconcile is idempotent after the superseding pick");
    }
    ctx_reset();
    {
        /* F8b: a moved data33 at t+6 commits AS TRUTH - no cset rides over
         * the pick, and the skip is surgical (the rows still assert) */
        audio_ctx_init(&c, &FAKE);
        audio_boot_load_ex(&c, 2, 1, 1);          /* saved DF 2 at the boot read */
        FC.data33 = 6;                            /* the store moved mid-window */
        FC.n_boot_df = 0;
        audio_reconcile(&c, AUDIO_BOOT, &st);
        CHECK(FC.n_boot_df == 0,
              "F8b: the moved data33 skips the boot cset (the pick already applied it)");
        CHECK(c.requested.df_shape == 6 && c.committed.df_shape == 6,
              "F8b: the moved data33 commits AS TRUTH on both sides (diff = 0)");
        CHECK(FC.n_boot_iir == 1,
              "F8b: the skip is surgical - the rows still asserted");
    }
    ctx_reset();
    {
        /* a saved character boots pending; the t+6 reconcile asserts the
         * rows and leaves the character to the edge loop (the shipped
         * split - no wasted apply against rails that are still down) */
        char p[512];
        FILE *f;
        snprintf(p, sizeof p, "%s/firchar", DPSMOD_STATE_DIR);
        if ((f = fopen(p, "w"))) { fputs("3\n", f); fclose(f); }
        audio_ctx_init(&c, &FAKE);
        audio_boot_load_ex(&c, -1, 0, 1);
        CHECK(c.pending && c.requested.fir == 3,
              "a saved character boots PENDING (the chip powers on at Standard)");
        FC.fail_op = OP_ENGAGE; FC.fail_left = 1;   /* rails down: the cset NACKs */
        unsigned n_seq0 = FC.n_seq;
        audio_reconcile(&c, AUDIO_BOOT, &st);
        CHECK(st.code == AUDIO_PENDING && c.pending && c.retries == 0 &&
              FC.n_seq == n_seq0,
              "the t+6 reconcile does NOT attempt the FIR (the edge loop owns it - the shipped split)");
        CHECK(c.committed.fir == 0,
              "the committed claim stays at the verified power-on state (Standard)");
        CHECK(FC.n_boot_iir == 1,
              "the rows asserted at t+6 even though the character is still pending");
        CHECK(c.disk.cfg.fir == 3,
              "the boot reconcile does NOT persist - the saved intent survives");
        audio_reconcile(&c, AUDIO_EDGE, &st);
        CHECK(st.code == AUDIO_PENDING && c.retries == 1 && c.committed.fir == 0,
              "edge 1 (rails down): the apply fails, budget consumed, the claim stays verified-Standard");
        audio_reconcile(&c, AUDIO_EDGE, &st);
        CHECK(st.code == AUDIO_APPLIED && c.committed.fir == 3 && !c.pending,
              "the next edge engages the saved character");
    }
    ctx_reset();
    {
        /* shipped parity for the DF cset guard: a SAVED character also
         * skips it (the fv != 0 guard read the CLAIM, not the verified
         * state - the edge loop owns the chip and the personality IS the
         * filter; a shape cset would disengage it at the first stream) */
        char p[512];
        FILE *f;
        snprintf(p, sizeof p, "%s/firchar", DPSMOD_STATE_DIR);
        if ((f = fopen(p, "w"))) { fputs("3\n", f); fclose(f); }
        FC.data33 = 3;
        audio_ctx_init(&c, &FAKE);
        audio_boot_load_ex(&c, 3, 1, 1);
        CHECK(c.pending && c.requested.fir == 3 && c.requested.df_shape == 3,
              "the saved-character boot: fir 3 pending, data33 3 owned");
        audio_reconcile(&c, AUDIO_BOOT, &st);
        CHECK(FC.n_boot_df == 0,
              "a SAVED character skips the boot DF cset too (the claim owns the chip - the shipped fv != 0 guard)");
        CHECK(FC.n_boot_iir == 1, "the rows still assert (the skip is surgical)");
        CHECK(st.code == AUDIO_PENDING && c.pending, "the character rides the edge loop");
    }

    printf("== J. restart coherence: a reload never resurrects a torn state\n");
    ctx_reset();
    {
        audio_ctx_init(&c, &FAKE);
        audio_request(&c, &(struct audio_change){ AUDIO_CH_FIR | AUDIO_CH_DPLL, 5, 0, 0, 9, 0 },
                      AUDIO_USER, &st);
        CHECK(st.code == AUDIO_APPLIED && c.committed.fir == 5 && c.committed.dpll == 9,
              "a combined pick commits both axes (ONE persisted write)");
        /* simulate the process dying: a fresh ctx reads the disk state */
        struct audio_ctx c2;
        audio_ctx_init(&c2, &FAKE);
        audio_boot_load(&c2, -1, 0);
        CHECK(c2.requested.fir == 5 && c2.requested.dpll == 9,
              "a restart loads the committed state as the new intent");
        CHECK(c2.disk.generation == c.disk.generation,
              "the persisted generation is exactly the committed-write count");
    }

    printf("== K. the status snapshot (step 5): runtime/status tracks every transition\n");
    ctx_reset();
    {
        char sp[512], b[1024];
        snprintf(sp, sizeof sp, "%s/runtime/status", DPSMOD_STATE_DIR);
        audio_ctx_init(&c, &FAKE);
        CHECK(audio_boot_load_ex(&c, -1, 0, 1) == 0, "K: the transitional boot load");
        {
            FILE *f = fopen(sp, "r");
            CHECK(f != NULL, "K: the boot load wrote runtime/status");
            size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
            if (f) fclose(f);
            b[n] = 0;
            CHECK(strstr(b, "audio_code=applied\n") != NULL &&
                  strstr(b, "audio_pending=0\n") != NULL,
                  "K: the boot load's snapshot (nothing pending: applied)");
        }
        audio_request(&c, FIR_REQ(2), AUDIO_USER, &st);
        {
            FILE *f = fopen(sp, "r");
            CHECK(f != NULL, "K: the request rewrote the snapshot");
            size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
            if (f) fclose(f);
            b[n] = 0;
            CHECK(strstr(b, "audio_code=applied\n") != NULL &&
                  strstr(b, "audio_effective_fir=2\n") != NULL &&
                  strstr(b, "audio_desired_fir=2\n") != NULL,
                  "K: the snapshot shows the committed character (applied)");
            CHECK(strstr(b, "audio_generation=1\n") != NULL,
                  "K: the snapshot carries the persisted generation");
            CHECK(strstr(b, "audio_table_unverified=0\n") != NULL,
                  "K: the verified engagement reports a coherent table identity");
        }
        /* a failed pick: the snapshot shows the kept previous + pending-free
         * state, and the write is atomic (no truncation window: the reader
         * either sees the old or the new complete file) */
        prime_engaged(&c, 3);
        FC.fail_op = OP_ENGAGE; FC.fail_left = 1000;
        audio_request(&c, FIR_REQ(5), AUDIO_USER, &st);
        {
            FILE *f = fopen(sp, "r");
            CHECK(f != NULL, "K: the failed pick rewrote the snapshot");
            size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
            if (f) fclose(f);
            b[n] = 0;
            CHECK(strstr(b, "audio_effective_fir=3\n") != NULL,
                  "K: the kept-prev reconcile is visible in the snapshot");
            CHECK(strstr(b, "audio_table_unverified=1\n") != NULL,
                  "K: the legacy residual is reported honestly (the failed pick's table sits behind reg37 - identity unverified)");
            CHECK(strstr(b, "audio_schema=1\n") != NULL &&
                  strstr(b, "# dpsmod 207 audio status") != NULL,
                  "K: the snapshot is the documented schema (CLI-parseable)");
        }
        /* the boot give-up: the snapshot records the abandonment */
        ctx_reset();
        audio_ctx_init(&c, &FAKE);
        c.pending = 1; c.requested.fir = 2;   /* direct intent injection */
        FC.fail_op = OP_ENGAGE; FC.fail_left = 1000;
        for (int i = 0; i < AUDIO_RETRY_MAX; i++)
            audio_reconcile(&c, AUDIO_EDGE, &st);
        CHECK(st.code == AUDIO_GAVE_UP, "K: the budget gave up");
        {
            FILE *f = fopen(sp, "r");
            CHECK(f != NULL, "K: the give-up wrote the snapshot");
            size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
            if (f) fclose(f);
            b[n] = 0;
            CHECK(strstr(b, "audio_code=gave_up\n") != NULL &&
                  strstr(b, "audio_effective_fir=0\n") != NULL &&
                  strstr(b, "audio_pending=0\n") != NULL,
                  "K: the give-up is visible: code, the Standard commit, nothing pending");
        }
    }

    if (n_fail) {
        printf("== %d RECONCILE CHECK(S) FAILED ==\n", n_fail);
        return 1;
    }
    printf("ALL AUDIO RECONCILE CHECKS PASSED (%s)\n", DPSMOD_STATE_DIR);
    return 0;
}
