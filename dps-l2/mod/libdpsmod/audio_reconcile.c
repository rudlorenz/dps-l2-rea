/* audio_reconcile.c — build 207, Phase 1 / WS1 step 2/3 (the
 * transaction + failure-commit policy; specs/audio_state_spec.md §4/§5).
 *
 * The single hardware writer: the synchronous transaction (§4) and the
 * failure-commit policy (§5 - the 206r4 semantics, restated from the
 * shipped fir_apply/fir_failed_reconcile they must preserve).  Everything
 * runs under ctx->mx; commit happens ONLY after verification.
 *
 * THE POLICY IS THE SHIPPED SHAPE (fir_failed_reconcile, verbatim
 * semantics): after a failed sequence the reconciler RE-READS reg 37 and
 * reconciles what is actually there - it never disengages speculatively:
 *   - prev != 0 and reg37==5 verified -> KEEP prev + the volume/IIR
 *     restore cave (which never touches reg 37 or the shape bits);
 *   - reg37==0 verified -> commit Standard + the saved-shape close;
 *   - neither verifies (rails down) -> the VER-53 rollback: the prev
 *     claim + the saved-shape close, degraded.
 * A REFUSED sequence (rc -1: the identity gate, an unwritable script,
 * nothing reached the chip) leaves the committed state standing and
 * SKIPS - it consumes no retry budget (the shipped gated saved-NOS
 * boot skip; the audio-edge retry for it is a tracked 207 item).
 *
 * PERSISTENCE VS BOOT INTENT: the disk file holds the SAVED config.  A
 * user request's outcome persists; a FAILED BOOT RETRY does NOT (the
 * saved intent survives retries AND restarts - only the GIVE-UP abandons
 * it: row back to Standard, the saved DF shape re-asserted, persisted).
 * commit_cfg() skips no-op writes (identical content = not a logical
 * change = no generation bump).
 *
 * Step 2 scope: driven against an in-memory fake backend (the §5
 * matrix, checks.audio-reconcile).  Step 3 = the behavior-preserving
 * legacy adapters (audio_hw_legacy.c) over the shipped statics; step 4
 * converts the callers.
 */
#include <string.h>
#include <errno.h>
#include <sys/stat.h>

#ifndef AS_LOG
#define AS_LOG(...) do { fprintf(stderr, "[audio_reconcile] " __VA_ARGS__); \
                         fputc('\n', stderr); } while (0)
#endif

#include "audio_reconcile.h"

/* ---------------- internals (mx HELD) ---------------- */

/* 207 Phase 1 step 5 (§10.4, the audio section): the read-only status
 * snapshot - <state>/runtime/status, key=value, written ATOMICALLY at
 * every request/reconcile transition (commit, pending, stale, give-up,
 * supersede).  Zero spawned processes (dpsmod_atomic_write); the
 * scrobbler/adb sections land with Phase 2's central status writer -
 * this file is the audio section only, and the in-memory API for
 * tests/CLI is audio_get_snapshot().  The write is best-effort: a
 * failure never touches the reconcile's outcome. */
static const char *audio_code_name(enum audio_status_code code)
{
    switch (code) {
    case AUDIO_APPLIED:    return "applied";
    case AUDIO_PENDING:    return "pending";
    case AUDIO_STALE:      return "stale";
    case AUDIO_KEPT_PREV:  return "kept_prev";
    case AUDIO_STANDARD:   return "standard";
    case AUDIO_UNVERIFIED: return "unverified";
    case AUDIO_REFUSED:    return "refused";
    case AUDIO_GAVE_UP:    return "gave_up";
    case AUDIO_FAILED:     return "failed";     /* the 207 sweep: real code, named */
    }
    return "?";
}

static void audio_status_write(const struct audio_ctx *c,
                               enum audio_status_code code)
{
    char dir[384], path[400], buf[640];
    if (snprintf(dir, sizeof dir, "%s/runtime", DPSMOD_STATE_DIR) >= (int)sizeof dir)
        return;
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) return;
    if (snprintf(path, sizeof path, "%s/status", dir) >= (int)sizeof path) return;
    int b = (c->committed.dither ? 0 : 0x80) | (c->committed.thd ? 0 : 0x40) |
            (c->committed.jit ? 0x20 : 0);
    int n = snprintf(buf, sizeof buf,
        "# dpsmod 207 audio status (read-only; spec 10.4)\n"
        "audio_schema=1\n"
        "audio_seq=%u\n"
        "audio_generation=%u\n"
        "audio_code=%s\n"
        "audio_pending=%d\n"
        "audio_retries=%u\n"
        "audio_effective_fir=%d\n"
        "audio_effective_df=%d\n"
        "audio_effective_iir=%d\n"
        "audio_effective_dpll=%d\n"
        "audio_effective_reg13=0x%02X\n"
        "audio_desired_fir=%d\n"
        "audio_desired_df=%d\n"
        "audio_reg37=%d\n"
        "audio_engaged=%d\n"
        "audio_table_unverified=%d\n",
        (unsigned)c->request_seq, (unsigned)c->disk.generation,
        audio_code_name(code), c->pending, c->retries,
        c->committed.fir, c->committed.df_shape, c->committed.iir,
        c->committed.dpll, b,
        c->requested.fir, c->requested.df_shape,
        c->observed.reg37, c->observed.engaged, c->observed.table_unverified);
    if (n < 0 || n >= (int)sizeof buf) return;
    dpsmod_atomic_write(path, buf, (size_t)n);
}

static void obs_refresh(struct audio_ctx *c)
{
    memset(&c->observed, 0, sizeof c->observed);
    c->observed.engaged = -1;
    c->observed.reg37 = -1;
    c->observed.shape_bits = -1;
    if (c->hw->read_observed)
        c->hw->read_observed(c->hw->ctx, &c->observed);
}

static int cfg_eq(const struct audio_config *a, const struct audio_config *b)
{
    return a->df_shape == b->df_shape && a->fir == b->fir && a->iir == b->iir &&
           a->dpll == b->dpll && a->jit == b->jit && a->dither == b->dither &&
           a->thd == b->thd;
}

/* the ONE commit path: committed <- cfg; ONE persisted atomic write
 * when `persist` and the disk content actually changes (§4 rule 5:
 * callers must have VERIFIED before reaching here). */
static int commit_cfg(struct audio_ctx *c, struct audio_config cfg,
                      int persist, struct audio_status *st)
{
    int moved = !cfg_eq(&c->committed, &cfg);
    c->committed = cfg;
    obs_refresh(c);
    st->disp = audio_display_resolve(&c->committed,
                                     c->pending ? &c->requested : NULL,
                                     &c->observed);
    if (persist && !cfg_eq(&c->disk.cfg, &cfg)) {
        /* 207: a FAILED save must roll the disk
         * view BACK - assigning cfg before the save meant a later
         * IDENTICAL commit saw a no-op diff and never persisted the
         * change (the write was skipped forever).  The in-memory
         * committed state moves either way; the retry is the next
         * commit that reaches this block with the same content. */
        struct audio_config prev_disk = c->disk.cfg;
        c->disk.cfg = cfg;
        if (audio_state_save(&c->disk) != 0) {
            c->disk.cfg = prev_disk;   /* the file still holds the old content */
            AS_LOG("commit: the persisted write FAILED - the disk view rolled "
                   "back (the write retries on the next commit)");
        }
    }
    /* the transitional mirror (audio_hw.h) - ONLY when the committed state
     * actually moved: a FAILED/refused request reaches the final commit
     * with the committed state unchanged, and re-writing the legacy
     * surface then would CREATE state files the old world never had
     * (the VER 54 commit-on-failure legs assert exactly that). */
    if (moved && c->hw->commit_notify)
        c->hw->commit_notify(c->hw->ctx, &c->committed);
    return 0;
}

/* §5 row 1's kept-character gate (the shipped fir_failed_reconcile
 * check): reg 37 verifies a character engaged AND the observation does
 * not name a DIFFERENT one.  The fingerprint's shape-bits-at-000 is a
 * CONSEQUENCE of an engaged personality (FIR_EN clears the cache shape
 * bits) - the harness asserts it on the end state, the gate is reg37. */
static int kept_prev_gate(const struct audio_ctx *c, int prev)
{
    if (prev < 1 || prev > 6) return 0;
    if (c->observed.reg37 != 5) return 0;
    if (c->observed.engaged >= 0 && c->observed.engaged != prev) return 0;
    return 1;
}

/* the §5 failure reconcile - fir_failed_reconcile's semantics, verbatim:
 * re-read what the chip verifies and commit THAT, closing the shape and
 * the rails on the way.  Never claims an engagement the chip contradicts;
 * the rails-down arm keeps the prev CLAIM (the VER-53 rollback). */
static int failed_apply_reconcile(struct audio_ctx *c, int prev, int persist,
                                  struct audio_status *st)
{
    obs_refresh(c);
    if (kept_prev_gate(c, prev)) {
        /* §5 row 1: the previous character survived - KEEP it.  The
         * restore cave never touches reg 37/the shape bits, so the
         * engaged character survives it (the rails may be down: the
         * failed script's mutes). */
        if (c->hw->volume_restore)
            c->hw->volume_restore(c->hw->ctx);
        struct audio_config cfg = c->committed;
        cfg.fir = prev;
        st->code = AUDIO_KEPT_PREV;
        AS_LOG("fir: the failed apply left character %d ENGAGED (reg37=5 "
               "verified) - the state kept at %d, the stock-shape close SKIPPED",
               prev, prev);
        return commit_cfg(c, cfg, persist, st);
    }
    if (c->observed.reg37 == 0) {
        /* §5 rows 2/4: the chip IS on the built-in shape - commit
         * Standard, reconcile the saved shape + the volumes. */
        if (c->hw->df_shape_close)
            c->hw->df_shape_close(c->hw->ctx);
        struct audio_config cfg = c->committed;
        cfg.fir = 0;
        st->code = AUDIO_STANDARD;
        AS_LOG("fir: the failed apply left the chip DISENGAGED (reg37=0 "
               "verified) - the state to Standard, the saved shape reconciled");
        return commit_cfg(c, cfg, persist, st);
    }
    /* §5 rows 3/5: neither verifies (rails down / NACK / blind) - the
     * VER-53 rollback: the prev claim (what played before the pick),
     * the saved shape + volumes closed, degraded. */
    if (c->hw->df_shape_close)
        c->hw->df_shape_close(c->hw->ctx);
    struct audio_config cfg = c->committed;
    if (c->observed.engaged >= 0)
        cfg.fir = c->observed.engaged;       /* a named observation wins */
    else
        cfg.fir = prev;                      /* the rollback claim */
    st->code = AUDIO_UNVERIFIED;
    AS_LOG("fir: the failed apply left the chip UNREADABLE (reg37 neither 5 "
           "nor 0) - the %d claim, degraded", cfg.fir);
    return commit_cfg(c, cfg, persist, st);
}

/* the FIR character route (§4 steps 3-6 + §5 rows 1-3): fire the ONE
 * sequence, verify, then either commit or reconcile the failure. */
static int fir_apply_target(struct audio_ctx *c, int target, int persist,
                            struct audio_status *st)
{
    int prev = c->committed.fir;

    int rc = c->hw->fir_apply_seq(c->hw->ctx, target);
    if (rc == -1) {
        /* NOTHING ran: the identity gate refused, the script could not
         * be written - the committed state stands; a boot retry SKIPS
         * (no budget consumption: the shipped gated saved-NOS skip; the
         * audio-edge retry for it is a tracked 207 item). */
        obs_refresh(c);
        st->code = AUDIO_REFUSED;
        AS_LOG("fir: the sequence for %d REFUSED (nothing ran) - the "
               "committed state stands", target);
        return 0;
    }
    if (rc == 0 && c->hw->fir_verify_engaged(c->hw->ctx, target) == 0) {
        struct audio_config cfg = c->committed;
        cfg.fir = target;
        st->code = AUDIO_APPLIED;
        return commit_cfg(c, cfg, persist, st);
    }
    /* rc -2 (the cset RAN, the shape bits may have moved) or the verify
     * failed: the §5 reconcile. */
    return failed_apply_reconcile(c, prev, persist, st);
}

/* the Standard close (§5 rows 4/5): the ONE batched sequence (the raw
 * reg37 close + the SAVED shape's cset + the volume restore), then the
 * saved==7-aware verify, then either commit or the same §5 reconcile. */
static int standard_apply(struct audio_ctx *c, int persist,
                          struct audio_status *st)
{
    int prev = c->committed.fir;
    int rc = c->hw->fir_apply_seq(c->hw->ctx, 0);
    if (rc == -1) {
        obs_refresh(c);
        st->code = AUDIO_REFUSED;
        AS_LOG("standard: the close REFUSED (nothing ran) - the committed "
               "state stands");
        return 0;
    }
    if (rc == 0 && c->hw->fir_verify_disengaged(c->hw->ctx) == 0) {
        struct audio_config cfg = c->committed;
        cfg.fir = 0;
        st->code = AUDIO_APPLIED;            /* the requested state, verified */
        return commit_cfg(c, cfg, persist, st);
    }
    /* a failed Standard close from an engaged character KEEPS the
     * character (it never disengaged) - exactly the §5 reconcile */
    return failed_apply_reconcile(c, prev, persist, st);
}

/* apply the DF shape axis (the write-through pick; spec §1).  A
 * SUCCESSFUL pick also clears the FIR axis (fir_personality_spec §5,
 * the shipped filt_apply coherence): the kernel's stock-restore branch
 * disengaged the custom personality - the row goes back to Standard.
 * Returns 0 when the axis settled either way, -1 when the cset failed
 * (the committed state stands, the shape is never claimed). */
static int df_apply_axis(struct audio_ctx *c, int shape, int persist,
                         struct audio_status *st)
{
    if (c->hw->apply_df_shape(c->hw->ctx, shape) == 0) {
        /* the write-through: data33 first (the player store), then the
         * mirror commit */
        if (c->hw->data33_set)
            c->hw->data33_set(c->hw->ctx, shape);
        struct audio_config cfg = c->committed;
        cfg.df_shape = shape;
        cfg.fir = 0;                  /* the cross-row coherence: a DF pick
                                        * re-routed oversampling - the
                                        * personality is no longer playing */
        return commit_cfg(c, cfg, persist, st);
    }
    /* §5 row 4: the DF cset failed - Standard stands if that is what
     * the chip verifies; the shape is NEVER claimed on a failed cset */
    obs_refresh(c);
    st->code = (c->observed.reg37 == 0) ? AUDIO_STANDARD : AUDIO_UNVERIFIED;
    AS_LOG("df: the shape-%d cset failed - the shape is not claimed", shape);
    return -1;
}

/* the row applies (VER-54: each row commits its state only after a
 * successful apply).  Commit-on-success per field, one write. */
static int row_apply(struct audio_ctx *c, const struct audio_change *ch,
                     int persist, struct audio_status *st)
{
    struct audio_config cfg = c->committed;
    int any = 0, failed = 0;
    if ((ch->mask & AUDIO_CH_IIR) && c->hw->apply_iir(c->hw->ctx, ch->iir) == 0) {
        cfg.iir = ch->iir; any = 1;
    } else if (ch->mask & AUDIO_CH_IIR) failed = 1;
    if ((ch->mask & AUDIO_CH_DPLL) && c->hw->apply_dpll(c->hw->ctx, ch->dpll) == 0) {
        cfg.dpll = ch->dpll; any = 1;
    } else if (ch->mask & AUDIO_CH_DPLL) failed = 1;
    if ((ch->mask & AUDIO_CH_REG13) &&
        c->hw->apply_reg13(c->hw->ctx, ch->reg13) == 0) {
        /* reg13 fields derive from the composed byte (settings v1 §2.4:
         * bit7 set = dither off, bit6 set = THD off, bit5 set = jitter on) */
        cfg.jit = (ch->reg13 & 0x20) != 0;
        cfg.dither = (ch->reg13 & 0x80) == 0;
        cfg.thd = (ch->reg13 & 0x40) == 0;
        any = 1;
    } else if (ch->mask & AUDIO_CH_REG13) failed = 1;
    if (!any) {
        st->code = AUDIO_FAILED;
        return -1;
    }
    st->code = failed ? AUDIO_UNVERIFIED : AUDIO_APPLIED;
    return commit_cfg(c, cfg, persist, st);
}

/* the row tail of a combined change (a pick may carry row fields next
 * to the FIR/DF axis): applied AFTER the axis settles successfully;
 * a row failure degrades the merged status, never the axis commit. */
static void apply_rows_tail(struct audio_ctx *c, const struct audio_change *ch,
                            int persist, struct audio_status *st)
{
    unsigned rowmask = ch->mask & (AUDIO_CH_IIR | AUDIO_CH_DPLL | AUDIO_CH_REG13);
    if (!rowmask || (st->code != AUDIO_APPLIED && st->code != AUDIO_STANDARD)) return;
    struct audio_change rch = { rowmask, 0, 0, ch->iir, ch->dpll, ch->reg13 };
    struct audio_status rst = *st;
    if (row_apply(c, &rch, persist, &rst) == 0) {
        if (rst.code != AUDIO_APPLIED) st->code = rst.code;
    } else {
        st->code = AUDIO_FAILED;
    }
}

/* the shared apply machinery (mx HELD): builds `want` from the change
 * and routes it through the FIR / Standard / DF / row sequences. */
static int apply_change(struct audio_ctx *c, const struct audio_change *ch,
                        int persist, struct audio_status *st)
{
    struct audio_config want = c->committed;
    if (ch->mask & AUDIO_CH_DF_SHAPE) want.df_shape = ch->df_shape;
    if (ch->mask & AUDIO_CH_FIR)      want.fir = ch->fir;
    if (ch->mask & AUDIO_CH_IIR)      want.iir = ch->iir;
    if (ch->mask & AUDIO_CH_DPLL)     want.dpll = ch->dpll;

    if (ch->mask & AUDIO_CH_FIR) {
        int rc = (want.fir >= 1 && want.fir <= 6)
                   ? fir_apply_target(c, want.fir, persist, st)
                   : standard_apply(c, persist, st);
        /* a refused or reconciled-failure outcome ENDS the transaction:
         * the DF shape is not re-asserted over a failed FIR axis */
        if (st->code == AUDIO_APPLIED || st->code == AUDIO_STANDARD) {
            if ((ch->mask & AUDIO_CH_DF_SHAPE) &&
                want.df_shape != c->committed.df_shape) {
                if (df_apply_axis(c, want.df_shape, persist, st) == 0)
                    st->code = AUDIO_APPLIED;
                else
                    st->code = AUDIO_UNVERIFIED;
            }
            apply_rows_tail(c, ch, persist, st);
        }
        return rc;
    }
    if (ch->mask & AUDIO_CH_DF_SHAPE) {
        if (df_apply_axis(c, want.df_shape, persist, st) == 0) {
            st->code = AUDIO_APPLIED;
            apply_rows_tail(c, ch, persist, st);
            return 0;
        }
        return 0;                       /* the §5 row-4/5 outcome stands */
    }
    return row_apply(c, ch, persist, st);
}

/* ---------------- the public API ---------------- */

void audio_ctx_init(struct audio_ctx *ctx, const struct audio_hw_ops *hw)
{
    memset(ctx, 0, sizeof *ctx);
    pthread_mutex_init(&ctx->mx, NULL);
    ctx->hw = hw;
    ctx->committed = audio_defaults();
    ctx->requested = ctx->committed;
    ctx->disk.schema = AUDIO_SCHEMA;
    ctx->disk.cfg = ctx->committed;
}

/* the boot load.  transitional (the 207 boot conversion): the §15.4
 * ordering forbids the one-way legacy archive while unconverted file
 * readers still exist (Phase 7 retires them first), so the boot imports
 * the saved view IN MEMORY - audio.conf persists at the first commit.
 * The committed seeding is the ratified §5 decision (a), 2026-12-22:
 * committed = the imported view with fir = 0 - a FIR personality is
 * RAM-volatile and NEVER engaged at power-on, and the rows/DF already
 * claim the saved values (the state on disk IS the row's claim), so
 * the only pending axis can be the FIR character.  The shipped kernels'
 * A2l power-on cache (reg12 0x1A, reg13 0xE0, patch hunk 9) is NOT the
 * displayed defaults - which is why the BOOT reconcile asserts the
 * rows unconditionally (see audio_reconcile) rather than diffing
 * against a fabricated "power-on config": the diff model never needs
 * to know the A2l constants, the boot assert is simply unconditional. */
int audio_boot_load_ex(struct audio_ctx *ctx, int data33, int have_data33,
                       int transitional)
{
    pthread_mutex_lock(&ctx->mx);
    if (transitional ?
        audio_state_import_legacy_view(&ctx->disk, data33, have_data33) != 0 :
        (audio_state_migrate_legacy(&ctx->disk, data33, have_data33) != 0 &&
         audio_state_load(&ctx->disk) != 0)) {
        pthread_mutex_unlock(&ctx->mx);
        return -1;
    }
    /* data33 is the OWNER of the DF selection (§1): a readable sysdata
     * wins over the file's mirror field */
    if (have_data33 > 0 && data33 >= 0 && data33 <= 7)
        ctx->disk.cfg.df_shape = data33;
    ctx->requested = ctx->disk.cfg;           /* the saved intent */
    ctx->committed = ctx->disk.cfg;            /* the rows' claim (the disk
                                                * view); corrected below */
    ctx->committed.fir = 0;                    /* the ratified power-on fact */
    ctx->pending = !cfg_eq(&ctx->committed, &ctx->requested);
    ctx->pending_seq = ctx->request_seq;
    ctx->retries = 0;
    obs_refresh(ctx);
    audio_status_write(ctx, ctx->pending ? AUDIO_PENDING : AUDIO_APPLIED);
    pthread_mutex_unlock(&ctx->mx);
    return 0;
}

int audio_boot_load(struct audio_ctx *ctx, int data33, int have_data33)
{
    return audio_boot_load_ex(ctx, data33, have_data33, 0);
}

int audio_request(struct audio_ctx *ctx, const struct audio_change *ch,
                  enum audio_reason why, struct audio_status *out)
{
    (void)why;
    pthread_mutex_lock(&ctx->mx);
    /* the transitional coherence (audio_hw.h): align committed from
     * the legacy surface while it still exists - the converted and
     * unconverted callers stay mutually coherent through the step-4
     * conversion, and the sync dies naturally at the one-time archive.
     * While an intent is PENDING, the FIR axis is the RECONCILER's: the
     * mirror then holds the row's CLAIM (the parked/boot pick - the
     * boot seed's "the rows claim the saved view" rule), not the
     * verified playing state, and adopting it here would collapse the
     * pending diff into an unverified claim (a parked pick re-picked
     * mid-park, or a Standard close over a park - report §35.2's park
     * made the window reachable; the boot seed already had it).  The
     * other axes keep syncing - no pending intent ever carries them
     * (the boot seed's diff is FIR-only; a park parks FIR-axis picks). */
    int pending_fir_claim = ctx->pending ? ctx->committed.fir : 0;
    int had_pending = ctx->pending;
    int mirror_fir = ctx->committed.fir;         /* the pre-sync committed (no sync: nothing adopted) */
    if (ctx->hw->legacy_sync) {
        ctx->hw->legacy_sync(ctx->hw->ctx, &ctx->committed);
        mirror_fir = ctx->committed.fir;         /* what the sync adopted (the mirror's claim) */
        if (ctx->pending) ctx->committed.fir = pending_fir_claim;
    }
    ctx->request_seq++;
    /* a user pick supersedes a pending boot intent and RESETS the
     * budget (§5 row 6: the retry budget resets when a new state is
     * adopted) */
    if (ctx->pending) {
        ctx->pending = 0;
        ctx->retries = 0;
    }
    struct audio_status st = { 0, { 0, 0, 0, 0 }, ctx->request_seq, ctx->retries };
    /* the ratified §5 amendment (report §35.2, the 207 device round):
     * a FIR-axis pick against DOWN rails PARKS as the pending intent
     * instead of running the sequence.  The idle device powers the DAC
     * down - every I2C transfer NOACKs (the round's dmesg evidence) -
     * so the sequence would burn its mute writes and verify greps
     * against a dead bus for seconds and then, by the failure policy,
     * kill the pick entirely.  The park is exactly the boot seed's
     * state (audio_boot_load_ex): requested = the pick, committed
     * unchanged (nothing was verified), pending = the live diff - the
     * row claims the pick through the transitional mirror (the same
     * rule that lets the row claim the SAVED character at boot), the
     * pick persists (a reboot re-parks it via the boot seed), and the
     * caller's edge watcher applies it at the first audio DMA edge
     * (the reconciler's EDGE retry owns it from here).  A pick that
     * equals the committed state needs no park at all - it resolves
     * as the idempotent APPLIED. */
    if ((ch->mask & AUDIO_CH_FIR) && ctx->hw->fir_rails_probe &&
        ctx->hw->fir_rails_probe(ctx->hw->ctx) == 0) {
        struct audio_config want = ctx->committed;
        if (ch->mask & AUDIO_CH_DF_SHAPE) want.df_shape = ch->df_shape;
        if (ch->mask & AUDIO_CH_FIR)      want.fir = ch->fir;
        if (ch->mask & AUDIO_CH_IIR)      want.iir = ch->iir;
        if (ch->mask & AUDIO_CH_DPLL)     want.dpll = ch->dpll;
        ctx->requested = want;
        ctx->pending = !cfg_eq(&want, &ctx->committed);
        if (ctx->pending) ctx->pending_seq = ctx->request_seq;
        ctx->retries = 0;
        if (!cfg_eq(&ctx->disk.cfg, &want)) {
            /* the pick persists: the ONE committed write for this
             * logical change, the commit_cfg rollback rule verbatim */
            struct audio_config prev_disk = ctx->disk.cfg;
            ctx->disk.cfg = want;
            if (audio_state_save(&ctx->disk) != 0) {
                ctx->disk.cfg = prev_disk;
                AS_LOG("park: the persisted write FAILED - the disk view rolled "
                       "back (the write retries on the next commit)");
            }
        }
        if (ctx->hw->commit_notify)
            ctx->hw->commit_notify(ctx->hw->ctx, &want);
        st.code = ctx->pending ? AUDIO_PENDING : AUDIO_APPLIED;
        st.disp = audio_display_resolve(&ctx->committed,
                                        ctx->pending ? &ctx->requested : NULL,
                                        &ctx->observed);
        st.request_seq = ctx->request_seq;
        st.retries = ctx->retries;
        if (out) *out = st;
        audio_status_write(ctx, st.code);
        AS_LOG("fir: rails down - the %d pick PARKED as the pending intent "
               "(the probe read no fresh reg-37 line; applied at the next audio edge)",
               ch->fir);
        pthread_mutex_unlock(&ctx->mx);
        return 0;
    }
    /* §1: ONE persisted write per logical change - the axes/rows commit
     * in memory (persist=0), then a single final write carries the
     * whole result (the no-op guard makes failures/refusals free) */
    int rc = apply_change(ctx, ch, 0, &st);
    commit_cfg(ctx, ctx->committed, 1, &st);
    /* a completed user request defines the new desired state - success
     * OR reconciled failure (the intent the user saw fail is dead) */
    ctx->requested = ctx->committed;
    /* the row must claim what plays: a request that entered over a
     * PENDING intent leaves the mirror holding the intent's claim (the
     * saved-view rule), and a resolution that did not MOVE committed
     * (a Standard close over a parked character, a reconciled failure)
     * never reached commit_notify's moved guard - reconcile the mirror
     * to the final committed FIR here.  Without a pending intent at
     * entry the mirror already holds committed (the sync adopted it),
     * so this is a no-op and the VER-54 commit-on-failure legs keep
     * their never-create-files guarantee. */
    if (had_pending && ctx->hw->commit_notify &&
        ctx->committed.fir != mirror_fir)
        ctx->hw->commit_notify(ctx->hw->ctx, &ctx->committed);
    st.request_seq = ctx->request_seq;
    st.retries = ctx->retries;
    if (out) *out = st;
    audio_status_write(ctx, st.code);
    pthread_mutex_unlock(&ctx->mx);
    return rc;
}

int audio_reconcile(struct audio_ctx *ctx, enum audio_reason why,
                    struct audio_status *out)
{
    pthread_mutex_lock(&ctx->mx);
    struct audio_status st = { 0, { 0, 0, 0, 0 }, ctx->request_seq, ctx->retries };

    /* 207 (ratified §5 decision (b), 2026-12-22): legacy_sync NO LONGER
     * runs at reconcile entry - it lives at REQUEST entry only.  At
     * boot the legacy files hold the SAVED INTENT, not live truth:
     * seeding committed from them here would zero the diff and the
     * saved FIR character would never apply. */

    /* §4 rule 2 + the ratified (b) ADOPT-AS-TRUTH: a moved data33 was
     * already applied by whoever moved it (the player's own boot
     * restore, or a DF pick through the converted picker) - it commits
     * as truth on BOTH sides, the diff clears, no cset rides over the
     * pick, and the budget resets (the adopt-time reset). */
    int d33_moved = 0;
    int d33_live = -1;                     /* the live sysdata read (-1 = unavailable) */
    if (ctx->hw->data33_get) {
        d33_live = ctx->hw->data33_get(ctx->hw->ctx);
        if (d33_live >= 0 && d33_live <= 7 && d33_live != ctx->requested.df_shape) {
            ctx->requested.df_shape = d33_live;
            ctx->committed.df_shape = d33_live;
            ctx->retries = 0;
            d33_moved = 1;
            AS_LOG("reconcile: data33 moved to %d mid-window - adopted AS TRUTH "
                   "(the pick already applied it), budget reset", d33_live);
        }
    }

    /* the ratified (a) BOOT ONE-SHOT ASSERT: the shipped kernels power
     * the DAC's A2l cache with reg12 0x1A / reg13 0xE0 (patch hunk 9)
     * - NOT the displayed defaults - so the shipped boot asserted the
     * rows UNCONDITIONALLY at t+6, absent state files included (the
     * readers' absent-file defaults), or every fresh/factory-reset/
     * never-touched-row boot would run the chip at the A2l values
     * while the rows claimed the defaults.  The reconciler keeps that
     * contract by asserting unconditionally at AUDIO_BOOT rather than
     * diffing against a fabricated "power-on config": the rows already
     * claim the requested values, so a successful assert commits
     * NOTHING (persist=0) - it corrects the chip to the rows' claim.
     * One-shot, exactly like the shipped boot: a failed row is logged
     * and stays claimed until the next pick; edge retries never
     * re-assert rows.  The saved DF shape cset carries the shipped
     * guards: an out-of-range/absent data33 skips it, and a CLAIMED
     * FIR character (requested.fir != 0 - an early pick or a saved
     * character; the loop owns the chip and the personality IS the
     * filter) skips it too (the shipped fv != 0 / F8 guard). */
    int boot_rows_bad = 0;
    if (why == AUDIO_BOOT) {
        int have_df = ctx->requested.df_shape >= 0 && ctx->requested.df_shape <= 7 &&
                      ctx->requested.fir == 0 && !d33_moved;
                      /* the shipped guards verbatim: a valid saved shape,
                       * NO character CLAIMED (requested.fir != 0 - the
                       * shipped fv != 0 guard: an early pick AND a saved
                       * character both mean the reapply/edge loop owns
                       * the chip and the personality IS the filter - a
                       * shape cset would fight it), and a move mid-window
                       * skips the cset (F8b: the pick already applied it
                       * - adopt-as-truth above) */
        if (ctx->hw->data33_get)
            /* the shipped boot's OWN guard: an unavailable or
             * out-of-range sysdata read skips the filter cset (the rows
             * still apply) - never trust the imported mirror alone */
            have_df = have_df && d33_live >= 0 && d33_live <= 7;
        int composed = (ctx->requested.dither ? 0 : 0x80) |
                       (ctx->requested.thd ? 0 : 0x40) |
                       (ctx->requested.jit ? 0x20 : 0);
        if (have_df) {
            if (!ctx->hw->boot_df_cset ||
                ctx->hw->boot_df_cset(ctx->hw->ctx, ctx->requested.df_shape) != 0)
                boot_rows_bad = 1;
        }
        if (ctx->hw->boot_iir_merge) {
            if (ctx->hw->boot_iir_merge(ctx->hw->ctx, ctx->requested.iir) != 0)
                boot_rows_bad = 1;
        }
        {
            struct audio_change rch = { AUDIO_CH_DPLL | AUDIO_CH_REG13,
                                        0, 0, 0, ctx->requested.dpll, composed };
            struct audio_status rst = { 0, { 0, 0, 0, 0 }, ctx->request_seq, 0 };
            if (row_apply(ctx, &rch, 0, &rst) != 0 || rst.code != AUDIO_APPLIED)
                boot_rows_bad = 1;
        }
        AS_LOG("boot: the t+6 one-shot assert (rows%s)%s",
               have_df ? " + the saved DF shape cset" : "",
               boot_rows_bad ? " - a row FAILED (logged; claimed until the next pick)" : "");
    }

    /* a USER request that landed after the pending intent was captured
     * supersedes it: the pick is already committed; the boot retry is
     * skipped (§4 rule 2, the stale-generation skip) */
    if (ctx->pending && ctx->request_seq != ctx->pending_seq) {
        ctx->pending = 0;
        ctx->retries = 0;                   /* the adopt-time budget reset */
        st.code = AUDIO_STALE;
        AS_LOG("reconcile: a newer request superseded the pending intent - skipped");
        st.disp = audio_display_resolve(&ctx->committed, NULL, &ctx->observed);
        st.request_seq = ctx->request_seq;
        if (out) *out = st;
        audio_status_write(ctx, st.code);
        pthread_mutex_unlock(&ctx->mx);
        return 0;
    }

    if (!ctx->pending) {
        st.code = AUDIO_APPLIED;            /* idempotent: nothing to do */
        if (boot_rows_bad) st.code = AUDIO_UNVERIFIED;   /* a boot row failed */
        st.disp = audio_display_resolve(&ctx->committed, NULL, &ctx->observed);
        st.request_seq = ctx->request_seq;
        if (out) *out = st;
        audio_status_write(ctx, st.code);
        pthread_mutex_unlock(&ctx->mx);
        return 0;
    }

    if (why == AUDIO_BOOT) {
        /* the shipped split, kept verbatim: t+6 asserts the rows + the
         * saved shape; the FIR character rides the AUDIO-EDGE loop (the
         * shipped reapply never attempted the character before an audio
         * edge either).  The boot seed makes the boot diff FIR-only, so
         * nothing else can be pending here; attempting the FIR at t+6
         * would only burn a script + cave cset against rails that are
         * almost always still down. */
        st.code = AUDIO_PENDING;
        st.disp = audio_display_resolve(&ctx->committed, &ctx->requested,
                                        &ctx->observed);
        st.request_seq = ctx->request_seq;
        st.retries = ctx->retries;
        if (boot_rows_bad) st.code = AUDIO_UNVERIFIED;
        if (out) *out = st;
        audio_status_write(ctx, st.code);
        pthread_mutex_unlock(&ctx->mx);
        return 0;
    }

    /* build the diff of requested vs committed and apply it.  A FAILED
     * retry reconciles the committed view but does NOT persist (the
     * saved intent survives retries and restarts); a SUCCESS or the
     * GIVE-UP persists.  A REFUSED sequence skips entirely (no budget). */
    struct audio_change ch = { 0, 0, 0, 0, 0, 0 };
    if (ctx->requested.fir != ctx->committed.fir) {
        ch.mask |= AUDIO_CH_FIR;
        ch.fir = ctx->requested.fir;
    }
    if (ctx->requested.df_shape != ctx->committed.df_shape) {
        ch.mask |= AUDIO_CH_DF_SHAPE;
        ch.df_shape = ctx->requested.df_shape;
    }
    if (ctx->requested.iir != ctx->committed.iir) {
        ch.mask |= AUDIO_CH_IIR;
        ch.iir = ctx->requested.iir;
    }
    if (ctx->requested.dpll != ctx->committed.dpll) {
        ch.mask |= AUDIO_CH_DPLL;
        ch.dpll = ctx->requested.dpll;
    }
    {   /* reg13: the three toggle fields diff through the COMPOSED byte */
        int b = (ctx->requested.dither ? 0 : 0x80) |
                (ctx->requested.thd ? 0 : 0x40) |
                (ctx->requested.jit ? 0x20 : 0);
        int cb = (ctx->committed.dither ? 0 : 0x80) |
                 (ctx->committed.thd ? 0 : 0x40) |
                 (ctx->committed.jit ? 0x20 : 0);
        if (b != cb) { ch.mask |= AUDIO_CH_REG13; ch.reg13 = b; }
    }

    if (ch.mask == 0) {                     /* coherent already (e.g. only the
                                             * data33 adoption remains) */
        ctx->pending = 0;
        st.code = AUDIO_APPLIED;
        if (boot_rows_bad) st.code = AUDIO_UNVERIFIED;   /* a boot row failed */
        st.disp = audio_display_resolve(&ctx->committed, NULL, &ctx->observed);
        st.request_seq = ctx->request_seq;
        if (out) *out = st;
        audio_status_write(ctx, st.code);
        pthread_mutex_unlock(&ctx->mx);
        return 0;
    }

    int rc = apply_change(ctx, &ch, 0 /* failed retries keep the saved intent */,
                          &st);
    if (st.code == AUDIO_REFUSED) {
        /* nothing ran (gated/unwritable): the intent stays pending, the
         * budget is NOT consumed (the shipped gated saved-NOS skip) */
        st.code = AUDIO_PENDING;
        st.disp = audio_display_resolve(&ctx->committed,
                                        &ctx->requested, &ctx->observed);
    } else if (rc == 0 && st.code == AUDIO_APPLIED) {
        /* the intent landed: success persists (a real change), the
         * pending clears, the budget resets */
        commit_cfg(ctx, ctx->committed, 1, &st);
        ctx->requested = ctx->committed;
        ctx->pending = 0;
        ctx->retries = 0;
        ctx->pending_seq = ctx->request_seq;
    } else if (rc == 0 && (why == AUDIO_EDGE || why == AUDIO_BOOT)) {
        ctx->retries++;
        if (ctx->retries >= AUDIO_RETRY_MAX) {
            /* §5 row 6: budget exhausted - the give-up.  State re-check
             * under the lock: the committed/observed coherence stands;
             * the saved intent is ABANDONED (persisted: row back to
             * Standard, the saved DF shape re-asserted per VER-53); a
             * mid-window pick is already committed by its own
             * audio_request. */
            AS_LOG("reconcile: retry budget exhausted (%d) - giving up; the "
                   "verified state is persisted, the intent abandoned",
                   ctx->retries);
            struct audio_config cfg = ctx->committed;
            /* VER-53 parity: the DF re-assert at give-up is NOT
             * diff-gated - repeated failed cave csets can have CLEARED
             * the cache's shape bits while the committed view still
             * claims the saved shape (the §29.13 residual), so equal
             * values do not mean an equal chip; the re-assert repairs
             * real damage (df_shape_reconcile's semantics). */
            if (ctx->requested.df_shape >= 0 && ctx->requested.df_shape <= 7) {
                if (ctx->hw->apply_df_shape(ctx->hw->ctx, ctx->requested.df_shape) == 0) {
                    if (ctx->hw->data33_set)
                        ctx->hw->data33_set(ctx->hw->ctx, ctx->requested.df_shape);
                    cfg.df_shape = ctx->requested.df_shape;
                }
            }
            commit_cfg(ctx, cfg, 1, &st);    /* the give-up persists */
            ctx->requested = ctx->committed;
            ctx->pending = 0;
            ctx->retries = 0;
            st.code = AUDIO_GAVE_UP;
        } else {
            st.code = AUDIO_PENDING;
            st.disp = audio_display_resolve(&ctx->committed,
                                            &ctx->requested, &ctx->observed);
        }
    }
    st.request_seq = ctx->request_seq;
    st.retries = ctx->retries;
    if (boot_rows_bad && st.code == AUDIO_APPLIED)
        st.code = AUDIO_UNVERIFIED;         /* a boot row failed */
    if (out) *out = st;
    audio_status_write(ctx, st.code);
    pthread_mutex_unlock(&ctx->mx);
    return rc;
}

void audio_get_snapshot(struct audio_ctx *ctx, struct audio_status *out)
{
    pthread_mutex_lock(&ctx->mx);
    out->code = ctx->pending ? AUDIO_PENDING : AUDIO_APPLIED;
    out->disp = audio_display_resolve(&ctx->committed,
                                      ctx->pending ? &ctx->requested : NULL,
                                      &ctx->observed);
    out->request_seq = ctx->request_seq;
    out->retries = ctx->retries;
    pthread_mutex_unlock(&ctx->mx);
}

int audio_committed_fir(struct audio_ctx *ctx)
{
    pthread_mutex_lock(&ctx->mx);
    int v = ctx->committed.fir;
    pthread_mutex_unlock(&ctx->mx);
    return v;
}

int audio_committed_df_shape(struct audio_ctx *ctx)
{
    pthread_mutex_lock(&ctx->mx);
    int v = ctx->committed.df_shape;
    pthread_mutex_unlock(&ctx->mx);
    return v;
}
