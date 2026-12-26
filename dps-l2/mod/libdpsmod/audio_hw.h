/* audio_hw.h — build 207, Phase 1 / WS1 step 2/3 (the target model;
 * specs/audio_state_spec.md §4/§5/§7).
 *
 * The hardware backend vtable.  The reconciler (audio_reconcile.c) drives
 * every RECONCILER-INITIATED hardware-audio operation through this
 * interface, so the §5 failure-commit policy can reason about what the
 * chip actually did.  207 note: the trace TU's own row machinery
 * (reg13_apply_pattern, iir_apply, the mixer routes) still OWNS the
 * actual amixer/es9038_test/fir.sh//dev/mem command lines - the legacy
 * backend #included into the same TU calls INTO those statics instead
 * of duplicating them, and the shipped row paths survive until the
 * Phase 7 conversion.  The vtable is the reconciler's ONE route, not
 * the TU's only command set.
 *
 * THE CONTRACT IS SEQUENCE-SHAPED, NOT OP-SHAPED - both real backends
 * apply a FIR character as ONE device-proven unit:
 *   - legacy: the identity-gated /dev/mem table swap -> the cave cset ->
 *     the READ-VERIFIED unity restore (fir_kmem_route), or the ONE
 *     fallback script (fir_write_script + a single sh(): the process
 *     budget - one spawn per logical sequence);
 *   - kernel ABI (Phase 3): the staging write + the apply sysfs op.
 * The reconciler therefore never interleaves its own op calls into the
 * middle of a character apply; it fires the sequence, then VERIFIES,
 * then reconciles per §5.  The shipped failure policy (fir_failed_
 * reconcile) is exactly this shape: it re-reads reg 37 and reconciles
 * what is actually there - it never disengages speculatively.
 *
 * Return convention (uniform): 0 = success.  fir_apply_seq additionally:
 *   -2 = RAN BUT FAILED (something reached the chip - the cache shape
 *        bits may have moved; the caller MUST reconcile), -1 = NOTHING
 * RAN (refused/gated/script-unwritable - the caller skips, the committed
 * state stands).  The verify ops return 0 = VERIFIED, 1 = INCONCLUSIVE
 * (the backend cannot confirm), -1 = CONTRADICTED (known elsewhere).
 * 207 note: both SHIPPED backends return 0/-1
 * only - the INCONCLUSIVE arm is reserved for the kernel ABI's v2
 * status (a v1 node either verifies or it does not); the reconciler
 * tests == VERIFIED and treats everything else as unverified, so a
 * future v2 backend can adopt the middle arm without touching policy.
 * A backend must never claim more than it can verify (spec §5 last row:
 * legacy reg 37 cannot distinguish tables - report identity unverified).
 */
#ifndef DPSMOD_AUDIO_HW_H
#define DPSMOD_AUDIO_HW_H

#include "audio_state.h"

struct audio_hw_ops {
    void *ctx;

    /* ---- the volume/IIR restore cave (the 9+iir cset): volumes up,
     * iir re-asserted, and it NEVER touches reg 37 or the shape bits -
     * an engaged character survives it (fir_failed_reconcile's rule). */
    int (*volume_restore)(void *ctx);

    /* ---- the FIR character sequence --------------------------------
     * which = 0 (the Standard close: raw reg37<-0 + the SAVED DF
     * shape's cset + the volume restore, ONE batched script) or 1..6
     * (the personality engage: the identity-gated kernel-table route or
     * the one-script fallback, rails included). */
    int (*fir_apply_seq)(void *ctx, int which);

    /* the engagement verify (the two-pass freshness-verified reg-37
     * readback; which must be engaged for a 0). */
    int (*fir_verify_engaged)(void *ctx, int which);

    /* the Standard verify: reg37 == 0 - EXCEPT Standard-with-saved-NOS,
     * which legitimately ends with the kernel NOS engaged (reg37 = 5);
     * the backend owns the saved==7 exception (it reads data33 itself,
     * exactly like the shipped fir_apply(0) close). */
    int (*fir_verify_disengaged)(void *ctx);

    /* the saved-DF-shape reconcile (df_shape_reconcile, verbatim): the
     * saved shape's cset (7 = NOS: the kernel cave, or the raw script
     * while gated) + the volume/IIR restore.  Never touches reg 37 on
     * the stock path.  The failure policy's close. */
    int (*df_shape_close)(void *ctx);

    /* ---- the row/DF applies (single csets / raw reg writes) ---- */
    int (*apply_df_shape)(void *ctx, int shape);     /* 0..7 (7 = NOS) */
    int (*apply_iir)(void *ctx, int iir);            /* 0..3, cset 9+iir */
    int (*apply_dpll)(void *ctx, int dpll);           /* 0..15 */
    int (*apply_reg13)(void *ctx, int composed);     /* the full reg-13 byte */

    /* ---- observation ---- */
    /* fill obs: engaged (verified 1..6 / verified-Standard 0 / -1
     * unknown), reg37 (raw, -1 unreadable), shape_bits (reg-7 [7:5],
     * -1 unknown), table_unverified.  The backend reports only what its
     * readbacks verify - legacy reg37 CANNOT name the table behind an
     * engagement (the §29.13 residual the kernel ABI closes). */
    int (*read_observed)(void *ctx, struct audio_observed *obs);

    /* ---- the boot-only routes (OPTIONAL; NULL = the boot leg falls
     * back to the row ops above).  The shipped t+6 assert (ratified §5
     * decision (a), 2026-12-22) uses TWO routes that differ from the
     * row/DF ops, and the boot leg must keep exact route parity:
     * boot_iir_merge = the es9038_test reg-7 merge (the BOOT IIR is the
     *   merge, not the row worker's 9+iir cave);
     * boot_df_cset = the RAW saved-shape cset of the shipped boot, NOT
     *   apply_df_shape/filt_apply (the picker's cross-row machinery
     *   resets firchar and would destroy the boot intent) - with the
     *   shipped NOS gate (7 + a latched dead kernel table refuses).
     * DPLL/reg13 reuse the row ops (byte-identical commands).  The
     * kernel ABI backend maps both onto the sysfs apply later. */
    int (*boot_iir_merge)(void *ctx, int iir);
    int (*boot_df_cset)(void *ctx, int shape);

    /* the player-owned data33 sysdata (a MIRRORED input, spec §1/§2;
     * -1 = unavailable).  The boot reconcile re-reads it under the
     * lock (§4 rule 2, the t+6 mid-window adoption); every VERIFIED DF
     * pick writes through (data33_set) - a failed pick must not claim
     * the player store. */
    int (*data33_get)(void *ctx);
    int (*data33_set)(void *ctx, int val);

    /* ---- the transition coherence (OPTIONAL; NULL = unused) ---------
     * Step-4's conversion scaffolding, removed with the Phase 7 legacy
     * cleanup - it MUST be gone before the boot migration archives
     * the files (specs/audio_state_spec.md §1).
     *
     * legacy_sync: at the start of every REQUEST (207 (b), ratified
     * 2026-12-22: NOT at reconcile entry - at boot the files hold the
     * saved intent, not live truth), lock held - the backend may align
     * `committed` from the transitional legacy surface, per field whose
     * legacy file still EXISTS (after the one-time archive they never
     * do, so the sync dies naturally).
     * commit_notify: after EVERY commit - the not-yet-converted readers
     * (row labels, the old boot machine, the harness scenarios) see
     * the committed state through the legacy files.  Both best-effort,
     * strictly one-way (reconciler -> legacy), zero spawns. */
    void (*legacy_sync)(void *ctx, struct audio_config *committed);
    void (*commit_notify)(void *ctx, const struct audio_config *committed);

    /* fir_rails_probe (OPTIONAL; NULL = the park is disabled): 1 = the
     * codec ANSWERS a register read right now, 0 = the bus is dead (the
     * idle device powers the DAC down; every transfer NOACKs - report
     * §35.2's device evidence).  A FIR-axis USER request against a dead
     * bus parks as the pending intent instead of burning the apply
     * sequence (the ratified §5 amendment).  The LEGACY probe (the
     * two-pass reg-37 readback count) is route-agnostic - the kernel ABI
     * backend inherits it with the ops copy. */
    int (*fir_rails_probe)(void *ctx);
};

#endif
