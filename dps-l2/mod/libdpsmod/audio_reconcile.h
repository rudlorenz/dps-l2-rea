/* audio_reconcile.h — build 207, Phase 1 / WS1 step 2 ("Reconciler
 * contract"; specs/audio_state_spec.md §2/§4/§5).
 *
 * The single hardware writer.  Every operation that can touch audio
 * state, chip registers, ALSA controls, scripts, or /dev/mem runs under
 * ctx->mx, SYNCHRONOUSLY (spec §4: stock click-thread behavior; the
 * async worker is deferred until an apply exists that is long enough
 * to matter - owner decision §15.9).
 *
 * Lock ordering (inherited from the shipped fir_mx rule): audio_mx is
 * the OUTER lock; the log mutex may be nested UNDER it, never the
 * reverse.
 */
#ifndef DPSMOD_AUDIO_RECONCILE_H
#define DPSMOD_AUDIO_RECONCILE_H

#include <pthread.h>
#include "audio_state.h"
#include "audio_hw.h"

/* the shipped boot failed-verify budget (libdpsmod_trace.c
 * FIR_REAPPLY_MAX: 5 retries, each ~one upload cycle at an audio edge) */
#define AUDIO_RETRY_MAX 5

enum audio_reason {
    AUDIO_USER = 0,      /* a picker/row action (the click thread) */
    AUDIO_BOOT,          /* the t+6 boot apply */
    AUDIO_EDGE,           /* an audio DMA edge retry */
    /* 207: the AUDIO_RECOVER "restart/self-heal after an ambiguous
     * failure" arm is DELETED - it was declared but never handled by any
     * path, and the retry policy is fully owned by AUDIO_EDGE/AUDIO_BOOT
     * (the §5 budget).  Do not re-add a reason the reconciler ignores. */
};

/* which fields an audio_change touches */
enum {
    AUDIO_CH_FIR      = 1u << 0,
    AUDIO_CH_DF_SHAPE = 1u << 1,
    AUDIO_CH_IIR      = 1u << 2,
    AUDIO_CH_DPLL     = 1u << 3,
    AUDIO_CH_REG13    = 1u << 4,
};

struct audio_change {
    unsigned mask;
    int fir;               /* 0..6 (0 = Standard) */
    int df_shape;          /* 0..7 (7 = NOS) - ALSO writes data33 (§1) */
    int iir;               /* 0..3 */
    int dpll;              /* 0..15 */
    int reg13;             /* the COMPOSED reg-13 byte */
};

/* the outcome, per the §5 table */
enum audio_status_code {
    AUDIO_STALE = 0,   /* skipped: a newer request superseded (§4 rule 2) */
    AUDIO_APPLIED,      /* verified and committed as requested */
    AUDIO_KEPT_PREV,    /* §5 row 1: the failed apply KEPT the engaged prev */
    AUDIO_STANDARD,     /* §5 rows 2/4: reconciled to a VERIFIED Standard */
    AUDIO_UNVERIFIED,   /* §5 rows 3/5: committed only what is verifiable,
                          * marked degraded (the legacy residual) */
    AUDIO_PENDING,      /* boot retry intent preserved, not applied yet */
    AUDIO_GAVE_UP,      /* budget exhausted; state re-checked under the lock */
    AUDIO_REFUSED,      /* the sequence ran NOTHING (the identity gate, an
                          * unwritable script): the committed state stands;
                          * a boot retry SKIPS, consuming no budget (the
                          * shipped gated saved-NOS skip) */
    AUDIO_FAILED,       /* hard failure; nothing committed */
};

struct audio_status {
    enum audio_status_code code;
    struct audio_display disp;
    uint32_t request_seq;
    unsigned retries;
};

struct audio_ctx {
    pthread_mutex_t mx;
    const struct audio_hw_ops *hw;
    struct audio_config committed;   /* what the UI represents as current */
    struct audio_config requested;   /* the desired state (boot intent too) */
    struct audio_observed observed;
    uint32_t request_seq;            /* stale-detection counter (§4 rule 2) */
    unsigned retries;                /* the boot/edge budget consumption */
    int pending;                     /* a desired state not yet achieved */
    uint32_t pending_seq;            /* the request_seq the pending was set at */
    struct audio_state_file disk;     /* the persisted view */
};

/* wire the ctx to a backend; safe to call once at startup (init paths
 * run before the UI exists, so no lock is taken yet). */
void audio_ctx_init(struct audio_ctx *ctx, const struct audio_hw_ops *hw);

/* the boot entry: load the persisted state (running the one-time
 * legacy migration when the file is absent but legacy files exist),
 * set requested from it.  data33 is imported as the df_shape owner
 * (spec §1) when the hw can read it.
 * 207 (ratified §5 2026-12-22): committed seeds from the imported view
 * with fir = 0 (a personality is RAM-volatile, never engaged at
 * power-on) - the BOOT reconcile then asserts the rows/DF
 * unconditionally (the A2l power-on cache is why; see audio_reconcile).
 * transitional = 1: the §15.4 ordering - import the view IN MEMORY,
 * no save, no one-way archive (Phase 7 retires the legacy file readers
 * first). */
int audio_boot_load_ex(struct audio_ctx *ctx, int data33, int have_data33,
                       int transitional);
int audio_boot_load(struct audio_ctx *ctx, int data33, int have_data33);

/* the synchronous apply (§4): lock -> snapshot -> re-read inputs ->
 * build-the-change -> execute -> verify -> COMMIT ONLY AFTER VERIFICATION (§5) ->
 * one persisted atomic write -> status.  A user request supersedes a
 * pending boot intent and RESETS its retry budget (§5 row 6). */
int audio_request(struct audio_ctx *ctx, const struct audio_change *ch,
                  enum audio_reason why, struct audio_status *out);

/* the idempotent reconcile: boot at t+6, audio-edge retries, recovery.
 * Re-reads data33 and the requested state UNDER the lock - a moved
 * data33 is adopted AS TRUTH (ratified §5 2026-12-22: committed :=
 * requested := d33, diff = 0 - whoever moved it already applied it).
 * At AUDIO_BOOT the one-shot row/DF assert runs first (the ratified (a)
 * A2l contract; see audio_boot_load_ex).  A superseded retry is
 * skipped (AUDIO_STALE); budget exhaustion gives up with the §5 row-6
 * state re-check under the lock. */
int audio_reconcile(struct audio_ctx *ctx, enum audio_reason why,
                   struct audio_status *out);

/* the committed/observed view for UI rows/labels (spec §3: labels
 * derive ONLY from the resolver; pending shows an explicit marker). */
void audio_get_snapshot(struct audio_ctx *ctx, struct audio_status *out);

/* tests/helpers: direct accessors (the snapshot content, field-wise) */
int audio_committed_fir(struct audio_ctx *ctx);
int audio_committed_df_shape(struct audio_ctx *ctx);

#endif
