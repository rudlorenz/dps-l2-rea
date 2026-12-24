/* audio_state.h — build 207, Phase 1 / WS1 step 1
 * ("Canonical state"; specs/audio_state_spec.md §1/§3).
 *
 * The versioned audio state file (MODDIR "/state/audio.conf") and the
 * display resolver.  This TU is deliberately PURE: no chip access, no
 * amixer, no sh(), no UI — load/save/migrate/clamp/resolve only, so it
 * is host-unit-testable (tests/audio_state_test.c, checks.audio-state)
 * and includable into libdpsmod_trace.c's translation unit unchanged.
 *
 * 207 SHIPS THIS (the pair flip armed the reconciler): the audio write
 * paths commit through audio.conf.  The legacy per-field files remain a
 * LIVE second surface until the Phase 7 reader conversion retires them
 * (the transitional mirror keeps the unconverted UI readers coherent -
 * see audio_hw.h).  The clamp/absent rules are ported EXACTLY from the
 * shipped readers (libdpsmod_trace.c):
 *   dpll   absent/out-of-range -> 15        (dpll_state)
 *   iir    absent/out-of-range -> 1         (iir_state: the stock V1.3
 *          bandwidth, 50 kHz - NOT the 47.44 the mod author's V1.1 ear
 *          wanted; 206r3 §29.12 settled this)
 *   fir    absent/out-of-range -> 0         (firchar_state: Standard)
 *   jit/dither/thd  nonzero -> 1            (flag_state; absent = 0)
 *   df_shape  the WRITE-THROUGH MIRROR of the player-owned data33
 *          (0..7, 7 = NOS): boot reads data33 as the source of truth,
 *          this field is never the owner (spec §1).
 */
#ifndef DPSMOD_AUDIO_STATE_H
#define DPSMOD_AUDIO_STATE_H

#include <stdint.h>
#include <stddef.h>

#define AUDIO_SCHEMA 1

/* the persisted configuration (spec §1).  Range/meaning per field:
 *   df_shape 0..7 (7 = NOS), fir 0..6 (0 = Standard), iir 0..3
 *   (the cset value is 9+iir), dpll 0..15, jit/dither/thd 0/1. */
struct audio_config {
    int df_shape;
    int fir;
    int iir;
    int dpll;
    int jit;
    int dither;
    int thd;
};

/* the on-disk record */
struct audio_state_file {
    uint32_t schema;
    uint32_t generation;        /* incremented on every committed write */
    struct audio_config cfg;
};

/* the verified/read-back hardware view (the reconciler maintains it;
 * step 1 defines only what display resolution needs).  engaged: the
 * VERIFIED engaged FIR personality 1..6, 0 = Standard verified,
 * -1 = unknown/unverified. */
struct audio_observed {
    int engaged;
    int reg37;                   /* the raw reg-37 readback: 5 = a character
                                  * is engaged (identity per `engaged`), 0 =
                                  * Standard, -1 = unreadable.  The §5 row-1
                                  * kept-prev fingerprint is reg37==5 with the
                                  * cache shape bits at 000 - legacy reg37
                                  * CANNOT distinguish WHICH table is loaded
                                  * (the §29.13 residual the kernel ABI
                                  * closes), so `engaged` may be -1 while
                                  * reg37==5. */
    int shape_bits;              /* reg-7 [7:5] cache shape when known, -1 = unknown.
                                  * 207 note: both
                                  * shipped backends currently report -1
                                  * (the legacy readback cannot attribute
                                  * shape bits to a character; the kernel
                                  * ABI v1 status does not report reg 7) -
                                  * the field is the RESERVED v2 contract,
                                  * consumed only when a backend can verify. */
    int table_unverified;        /* the legacy backend could not verify table identity */
};

/* what every label/row/highlight derives from (spec §3) */
struct audio_display {
    int fir;                     /* the effective FIR character, 0 = none applies */
    int df_shape;                /* the DF selection that applies when fir == 0 (0..7) */
    int pending;                 /* a desired state exists that is NOT applied yet */
    int unverified;              /* mark degraded/pending-error: never claim unverified */
};

/* ---- API ---- */

/* the documented default contract (spec §1): DPLL 15, reg13 0xC0
 * (jit/dither/thd all 0), FIR Standard, iir the stock 1 (50 kHz),
 * df_shape the stock player's data33 default 0 (Fast Min-Phase in the
 * mod's compensated label order). */
struct audio_config audio_defaults(void);

/* paths (MODDIR-relative; MODDIR is overridable for tests/seams) */
int audio_state_path(char *out, size_t n);
int audio_state_dir(char *out, size_t n);

/* load.  Absent file -> defaults (generation 0).  Valid schema with a
 * bad field -> per-field clamp/reset + a logged warning.  Corrupt
 * (no/invalid schema line, unreadable) -> back the file up ONCE as
 * audio.conf.corrupt, use defaults, log.  Schema newer than this
 * reader -> NEVER overwritten later: in-memory defaults + log, and
 * audio_state_save() refuses for the process lifetime.
 * Returns 0 on success (any of the above), -1 only on hard errors. */
int audio_state_load(struct audio_state_file *st);

/* the committed write (spec §1): bumps generation, one atomic write
 * (temp + fsync + rename + dir fsync) covering ALL fields.  Refuses
 * while a newer-schema file was seen.  Returns 0/-1. */
int audio_state_save(struct audio_state_file *st);

/* shared utility (extracted early so surviving legacy state
 * writers use it too): atomic small-file write, never truncates the
 * live file.  Returns 0/-1. */
int dpsmod_atomic_write(const char *path, const char *data, size_t len);

/* one-time legacy migration (spec §1): import firchar/iir/dpll/jit/
 * dith/thd (+ data33 into df_shape when have_data33 and in range),
 * VERIFY the written file, then archive the legacy files under
 * state/legacy/.  Importing honors the shipped reader rules above;
 * absent legacy files mean their defaults.  have_data33 < 0 = the
 * player's sysdata was unavailable -> df_shape stays default.
 * Returns 0 = migrated (or nothing to migrate), -1 = verify failed
 * (the legacy files are NOT archived in that case). */
int audio_state_migrate_legacy(struct audio_state_file *st,
                               int data33, int have_data33);

/* 207 Phase 1 (the boot conversion): the TRANSITIONAL boot view - the
 * same per-field import rules, IN MEMORY: nothing saved, nothing
 * archived (the §15.4 ordering: the one-way archive only runs after
 * Phase 7 retires the unconverted legacy file readers).  Returns 0/-1. */
int audio_state_import_legacy_view(struct audio_state_file *st,
                                   int data33, int have_data33);

/* display resolution (spec §3): committed config + the pending
 * request + the observed view -> the effective axes.  Never claims a
 * character the observation contradicts (§5: committed UI state and
 * the verified chip agree). */
struct audio_display audio_display_resolve(const struct audio_config *cfg,
                                            const struct audio_config *requested,
                                            const struct audio_observed *obs);

#ifdef DPSMOD_TEST
/* test seam ONLY: reset the process-lifetime latches between in-process
 * scenarios (the unit battery runs many boots in one process). */
void audio_state_test_reset(void);
#endif

#endif
