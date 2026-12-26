/* audio_hw_legacy.c — build 207, Phase 1 / WS1 step 3 (the extraction;
 * specs/audio_state_spec.md §7: audio_hw_legacy, "the current route,
 * behavior-preserving extraction").
 *
 * The shipped route behind the audio_hw_ops vtable.  Every method is a
 * thin adapter over the EXISTING, device-proven statics of
 * libdpsmod_trace.c - no behavior is reimplemented here, exactly so
 * the harness's VER 53/54 fix scenarios stay the authority for the route
 * itself.  This TU is #included from the END of libdpsmod_trace.c
 * (behind the DPSMOD_RECONCILER seam - the shipped build compiles none
 * of this and its bytes stay identical until the 207 pair) and from
 * the harness build, where the sh()/readback interposers give the ops
 * the fake chip.
 *
 * LOCKING: the shipped statics expect fir_mx HELD by their callers
 * (fir_apply/filt_apply take it themselves at the outer level; the
 * helpers are called inside those sections).  The reconciler holds
 * audio_mx instead, so every adapter takes fir_mx around its static
 * call - audio_mx outer, fir_mx + the log mutex nested under, never
 * the reverse (the shipped ordering rule).  The adapters never nest.
 *
 * THE PROCESS BUDGET (spec §6): the happy path costs exactly the
 * shipped sequence - one sh() script (the fallback route) or the
 * direct /dev/mem route + one cave cset, plus the two-pass verify the
 * shipped apply already paid.  read_observed() never adds spawns when
 * a verify just ran: it reports the CACHED readback (below); a cold
 * observation (boot/edge/DF-failure) pays the shipped two-pass once.
 */
#ifndef DPSMOD_AUDIO_RECONCILE_H
#error "audio_hw_legacy.c must be included after audio_reconcile.c (the vtable types)"
#endif

/* the cached last-verified reg-37 readback: warmed by the verify ops,
 * reported by read_observed without re-spawning the dmesg pipelines
 * (the commit path's obs refresh is free on the happy path).  -2 =
 * cold (no readback this transaction).  lhw_filt_last_st (the seam-
 * captured filt_apply cset outcome) is declared with fir_mx in
 * libdpsmod_trace.c - before filt_apply, which assigns it. */
static int lhw_last_reg37 = -2;

static int lhw_volume_restore(void *ctx)
{
    (void)ctx;
    char cmd[128];
    snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER " %d", 9 + iir_state());
    pthread_mutex_lock(&fir_mx);
    int st = sh(cmd);
    pthread_mutex_unlock(&fir_mx);
    return st;
}

/* the rails probe (report §35.2): the codec's readability, through the
 * SAME two-pass reg-37 readback the verify rides - any fresh line
 * counts (the probe asks "does the chip answer", not "what does it
 * hold").  Route-agnostic: the physical chip + the kernel's readback
 * print are the same whichever backend applies transactions, so the
 * kernel ABI backend inherits this probe with the ops copy. */
static int lhw_fir_rails_probe(void *ctx)
{
    (void)ctx;
    pthread_mutex_lock(&fir_mx);
    int live = fir_probe_reg37_live();
    pthread_mutex_unlock(&fir_mx);
    return live;
}

/* the FIR character sequence: fir_apply_only's route verbatim - the
 * identity-gated /dev/mem swap + the cave cset + the read-verified
 * unity restore (fir_kmem_route), or the ONE fallback script.  Its
 * return codes ARE the contract: 0 landed, -2 ran-but-failed (the
 * cset ran, the shape bits moved, the caller must reconcile), -1
 * nothing ran (the gate refused / the script was unwritable). */
static int lhw_fir_apply_seq(void *ctx, int which)
{
    (void)ctx;
    lhw_last_reg37 = -2;                    /* a new transaction: cold */
    pthread_mutex_lock(&fir_mx);
    int rc = fir_apply_only(which);
    pthread_mutex_unlock(&fir_mx);
    return rc;
}

/* the engagement verify: the two-pass freshness-verified reg-37
 * readback.  `which` is UNUSED by legacy on purpose - reg 37 reports
 * "a personality engaged" (0x05) and can NEVER name WHICH one (the
 * §29.13 residual the kernel ABI closes); the reconciler's commit of
 * the requested target rides on rc==0 (the cset uploaded the table we
 * just verified into kernel memory) + this engagement readback,
 * exactly like the shipped fir_apply. */
static int lhw_fir_verify_engaged(void *ctx, int which)
{
    (void)ctx; (void)which;
    pthread_mutex_lock(&fir_mx);
    int ok = fir_verify_reg37(0x05);
    pthread_mutex_unlock(&fir_mx);
    lhw_last_reg37 = ok ? 5 : -2;           /* warm the cache either way:
                                             * the fresh line said 5 or said
                                             * something/nothing */
    return ok ? 0 : -1;
}

/* the Standard verify - the saved==7 exception lives here, exactly
 * like the shipped fir_apply(0) close: Standard-with-saved-NOS
 * legitimately ends with the kernel NOS engaged (reg37 == 5). */
static int lhw_fir_verify_disengaged(void *ctx)
{
    (void)ctx;
    int saved = orig_get ? orig_get(33) : -1;
    pthread_mutex_lock(&fir_mx);
    int ok = fir_verify_reg37(saved == 7 ? 0x05 : 0x00);
    pthread_mutex_unlock(&fir_mx);
    lhw_last_reg37 = ok ? (saved == 7 ? 5 : 0) : -2;
    return ok ? 0 : -1;
}

/* the saved-DF-shape close: df_shape_reconcile verbatim (the saved
 * shape's cset, 7 = NOS: the kernel cave or the raw script while
 * gated; + the volume/IIR restore). */
static int lhw_df_shape_close(void *ctx)
{
    (void)ctx;
    pthread_mutex_lock(&fir_mx);
    df_shape_reconcile();
    pthread_mutex_unlock(&fir_mx);
    return 0;
}

/* the DF pick: filt_apply verbatim - the mixer cset (the gated-NOS raw
 * script arm included), the success-gated data33 write-through, the
 * cross-row firchar->Standard coherence, and the IIR re-assert.  It
 * still writes the LEGACY surface (data33 via the player store,
 * firchar, the iir re-assert) so both state surfaces stay coherent
 * through the step-4 transition; the reconciler commits the same axes
 * to audio.conf.  filt_apply reports no status: the seam-captured
 * lhw_filt_last_st carries the cset's outcome.  NO fir_mx here:
 * filt_apply takes it itself (the non-recursive mutex would deadlock). */
static int lhw_apply_df_shape(void *ctx, int shape)
{
    (void)ctx;
    if (shape < 0 || shape >= NFILT) return -1;
    lhw_last_reg37 = -2;                    /* a new transaction: cold */
    lhw_filt_last_st = -1;
    filt_apply(shape);
    return lhw_filt_last_st;
}

/* the IIR row pick: the IIRAPPLY cave cset (9+v) - the full stock
 * save-volumes/mute/write/restore discipline the row worker uses.
 * (iir_apply() is the RAW reg-7 merge - a different operation, used
 * inside the DF/reconcile tails; it is NOT the row pick.) */
static int lhw_apply_iir(void *ctx, int v)
{
    (void)ctx;
    if (v < 0 || v > 3) return -1;
    char cmd[128];
    snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER " %d", 9 + v);
    return sh(cmd);
}

static int lhw_apply_dpll(void *ctx, int v)
{
    (void)ctx;
    char cmd[128];
    snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER_DPLL " %d", v);
    return sh(cmd);
}

static int lhw_apply_reg13(void *ctx, int composed)
{
    (void)ctx;
    return reg13_apply_pattern(composed);
}

/* ---- the boot-only routes (audio_hw.h): the shipped t+6 assert's exact
 * routes, kept separate from the row ops because the shipped boot used
 * different mechanisms than the row workers - the reg-7 MERGE (the test
 * node) instead of the 9+iir cave, and the RAW mixer cset instead of
 * filt_apply (whose cross-row firchar reset would destroy the boot's
 * saved-character intent).  The boot NOS gate (7 + a latched dead kernel
 * table refuses: raw writes cannot land at rails-down t+6) rides with
 * the DF cset, exactly like the shipped boot_audio_apply guard. */
static int lhw_boot_iir_merge(void *ctx, int v)
{
    (void)ctx;
    if (v < 0 || v > 3) return -1;
    iir_apply(v);                     /* the shipped merge: fire-and-log */
    return 0;
}

static int lhw_boot_df_cset(void *ctx, int shape)
{
    (void)ctx;
    if (shape < 0 || shape >= NFILT) return -1;
    if (shape == 7 && fir_kmem_dead) {
        L("boot: saved filter NOS but the kernel table is gated - the boot NOS cset skipped (raw writes cannot land at rails-down); re-pick NOS during playback");
        return -1;
    }
    char cmd[160];
    snprintf(cmd, sizeof cmd, "amixer -q cset " MIXER " %d", mixer_of[shape]);
    pthread_mutex_lock(&fir_mx);     /* serialize with FIR applies - value 8 fires the cave */
    int st = sh(cmd);
    pthread_mutex_unlock(&fir_mx);
    L("boot: saved filter %d -> mixer %d cset status %d", shape, mixer_of[shape], st);
    return st;
}

/* the observation.  Legacy can see reg 37 (the two-pass readback) and
 * NOTHING about table identity: an engagement is reported as
 * engaged=-1 + table_unverified (the honest residual - spec §5 last
 * row).  Warm cache (a verify ran this transaction): free.  Cold
 * (boot/edge reconcile, a DF failure): one shipped two-pass readback
 * for a definitive 5-or-0 answer, else unreadable.  shape_bits: the
 * reg-7 readback exists but is not wired into observed yet (step 4
 * refinement if a scenario needs it) - reported unknown. */
static int lhw_read_observed(void *ctx, struct audio_observed *obs)
{
    (void)ctx;
    memset(obs, 0, sizeof *obs);
    int r = lhw_last_reg37;
    if (r == -2) {
        pthread_mutex_lock(&fir_mx);
        int five = fir_verify_reg37(0x05);
        int zero = five ? 0 : fir_verify_reg37(0x00);
        pthread_mutex_unlock(&fir_mx);
        r = five ? 5 : (zero ? 0 : -1);
        lhw_last_reg37 = r;
    }
    if (r == 5) {
        obs->reg37 = 5;
        obs->engaged = -1;                  /* identity UNNAMEABLE (the residual) */
        obs->table_unverified = 1;
    } else if (r == 0) {
        obs->reg37 = 0;
        obs->engaged = 0;
    } else {
        obs->reg37 = -1;
        obs->engaged = -1;
        obs->table_unverified = 1;
    }
    obs->shape_bits = -1;
    return 0;
}

static int lhw_data33_get(void *ctx)
{
    (void)ctx;
    return orig_get ? orig_get(33) : -1;
}

static int lhw_data33_set(void *ctx, int val)
{
    (void)ctx;
    if (val < 0 || val >= NFILT) return -1;
    ((data_set_t)TR_DATA_SET)(33, val);
    return 0;
}

/* ---------------- the transitional coherence (step 4) ----------------
 * legacy_sync: committed <- the legacy surface, using the shipped
 * readers' exact rules (absent file = its documented default; needed
 * while the old paths/scenarios prime state through the files - e.g.
 * the VER-54 fix scenarios' `firchar_write(3)` setups).
 * commit_notify: the legacy files <- committed, so the not-yet-converted
 * readers (row labels, the old boot machine) see the reconciler's
 * commits.  REMOVED with the Phase 7 legacy cleanup; must be gone
 * before the boot migration archives the files.  Zero spawns both. */
static void lhw_legacy_sync(void *ctx, struct audio_config *committed)
{
    (void)ctx;
    /* the shipped readers' EXACT rules - and an ABSENT file reads as its
     * documented default (the fresh-boot contract; audio_state's
     * AUDIO_DEFAULTS match these per field).  Syncing the default too -
     * not skipping the field - matters: a scenario (or, post-archive, the
     * removed mirror) can make the file vanish while committed still
     * holds a stale value; the committed view must follow the surface
     * the old readers see, or the mirror resurrects the stale value.
     * df_shape never syncs: data33 is the owner and the reconciler
     * reads it through data33_get at its own seams. */
    committed->fir    = firchar_state();
    committed->iir    = iir_state();
    committed->dpll   = dpll_state();
    committed->jit    = flag_state(MOD13_JIT, 0);
    committed->dither = flag_state(MOD13_DITH, 0);
    committed->thd    = flag_state(MOD13_THD, 0);
}

static void lhw_commit_notify(void *ctx, const struct audio_config *cfg)
{
    (void)ctx;
    firchar_write(cfg->fir);
    FILE *f;
    if ((f = fopen(MODDIR "/iir", "w")))  { fprintf(f, "%d\n", cfg->iir); fclose(f); }
    if ((f = fopen(MODDIR "/dpll", "w"))) { fprintf(f, "%d\n", cfg->dpll); fclose(f); }
    if ((f = fopen(MOD13_JIT, "w")))  { fprintf(f, "%d\n", cfg->jit ? 1 : 0); fclose(f); }
    if ((f = fopen(MOD13_DITH, "w"))) { fprintf(f, "%d\n", cfg->dither ? 1 : 0); fclose(f); }
    if ((f = fopen(MOD13_THD, "w")))  { fprintf(f, "%d\n", cfg->thd ? 1 : 0); fclose(f); }
}

const struct audio_hw_ops audio_hw_legacy_ops = {
    .ctx = NULL,
    .volume_restore = lhw_volume_restore,
    .fir_apply_seq = lhw_fir_apply_seq,
    .fir_rails_probe = lhw_fir_rails_probe,
    .fir_verify_engaged = lhw_fir_verify_engaged,
    .fir_verify_disengaged = lhw_fir_verify_disengaged,
    .df_shape_close = lhw_df_shape_close,
    .apply_df_shape = lhw_apply_df_shape,
    .apply_iir = lhw_apply_iir,
    .apply_dpll = lhw_apply_dpll,
    .apply_reg13 = lhw_apply_reg13,
    .read_observed = lhw_read_observed,
    .boot_iir_merge = lhw_boot_iir_merge,
    .boot_df_cset = lhw_boot_df_cset,
    .data33_get = lhw_data33_get,
    .data33_set = lhw_data33_set,
    .legacy_sync = lhw_legacy_sync,
    .commit_notify = lhw_commit_notify,
};
