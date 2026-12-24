/* audio_hw_kernel.c — build 207, Phase 3 / WS2 step 4 (spec §5 "Userspace
 * selection and compatibility"; dpsmod_fir_abi.h for the records).
 *
 * The kernel-ABI backend.  It activates ONLY when fir_status reports the
 * expected ABI; a missing node or an ABI mismatch keeps audio_hw_legacy
 * for the transition period (one clear status line, fir_transport=...).
 *
 * WHAT THE ABI REPLACES: the FIR TABLE TRANSACTION only - the apply and its
 * verifies.  The row/DF/boot/data33 ops stay the LEGACY adapters verbatim
 * (single amixer csets, the es9038_test merge, the player store): they carry
 * no /dev/mem and no rodata risk.  The vtable is therefore a CLONE of
 * audio_hw_legacy_ops with the table-transaction entries overridden at
 * detect time - no duplication, and the harness's legacy scenarios stay the
 * authority for everything not overridden.
 *
 * THE CONTRACTS UNCHANGED (audio_hw.h): fir_apply_seq returns 0 landed /
 * -2 ran-but-failed (the caller MUST reconcile) / -1 nothing ran; the
 * verify ops return 0 verified / -1 contradicted (the kernel status is
 * CONCLUSIVE - no 1-inconclusive arm; that is the point of the ABI).
 * read_observed: the kernel NAMES the table (personality_id) - the §29.13
 * residual (legacy reg 37 cannot name the engagement) is CLOSED here.
 *
 * THE PROCESS BUDGET: one fopen/fwrite/fclose per APPLY (the whole record
 * in one write - the kernel processes it at close, the same per-write
 * sysfs semantics the harness models) plus one status read.  REVERT is
 * the same single write (the flag folds the disengage into fir_apply - no
 * separate node, spec §5).
 *
 * LOCKING: same shape as the legacy adapters - audio_mx outer (the
 * reconciler), fir_mx + the log mutex nested, never the reverse.  The
 * kernel driver mutex serializes the register side against mixer puts;
 * userspace keeps its own fir_mx for the state-file/label sections.
 */
#ifndef DPSMOD_AUDIO_RECONCILE_H
#error "audio_hw_kernel.c must be included after audio_reconcile.c (the vtable types)"
#endif
#include "dpsmod_fir_abi.h"

/* the transport label the support lines print (spec §5): one clear line at
 * detect; the harness asserts the string. */
static const char *khw_transport = "legacy";

const char *audio_hw_transport(void)
{
    return khw_transport;
}

/* ---------------- the status record ---------------- */

struct khw_status {
    int have;                        /* the file parsed at all             */
    int abi, active, personality, reg37;
    int last_error, volumes_restored, generation;
};

/* parse one key=value line set; unknown keys ignored (the kernel may append) */
static void khw_status_parse(struct khw_status *st, const char *buf)
{
    const char *p = buf;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[128];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = 0;
        if (!strncmp(line, DPSMOD_FIR_S_ABI, sizeof DPSMOD_FIR_S_ABI - 1))
            st->abi = atoi(line + sizeof DPSMOD_FIR_S_ABI - 1);
        else if (!strncmp(line, DPSMOD_FIR_S_ACTIVE, sizeof DPSMOD_FIR_S_ACTIVE - 1))
            st->active = atoi(line + sizeof DPSMOD_FIR_S_ACTIVE - 1);
        else if (!strncmp(line, DPSMOD_FIR_S_PERSONALITY, sizeof DPSMOD_FIR_S_PERSONALITY - 1))
            st->personality = atoi(line + sizeof DPSMOD_FIR_S_PERSONALITY - 1);
        else if (!strncmp(line, DPSMOD_FIR_S_REG37, sizeof DPSMOD_FIR_S_REG37 - 1))
            st->reg37 = atoi(line + sizeof DPSMOD_FIR_S_REG37 - 1);
        else if (!strncmp(line, DPSMOD_FIR_S_LAST_ERROR, sizeof DPSMOD_FIR_S_LAST_ERROR - 1))
            st->last_error = atoi(line + sizeof DPSMOD_FIR_S_LAST_ERROR - 1);
        else if (!strncmp(line, DPSMOD_FIR_S_VOLUMES_RESTORED, sizeof DPSMOD_FIR_S_VOLUMES_RESTORED - 1))
            st->volumes_restored = atoi(line + sizeof DPSMOD_FIR_S_VOLUMES_RESTORED - 1);
        else if (!strncmp(line, DPSMOD_FIR_S_GENERATION, sizeof DPSMOD_FIR_S_GENERATION - 1))
            st->generation = atoi(line + sizeof DPSMOD_FIR_S_GENERATION - 1);
        p = eol ? eol + 1 : p + strlen(p);
    }
}

static int khw_status_read(struct khw_status *st)
{
    memset(st, 0, sizeof *st);
    st->have = 0;
    FILE *f = fopen(DPSMOD_FIR_SYSFS_ROOT "/fir_status", "r");
    if (!f) return -1;                          /* no node: no driver ABI */
    char buf[512];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    if (!n) return -1;
    buf[n] = 0;
    khw_status_parse(st, buf);
    st->have = 1;
    return 0;
}

/* ---------------- the crc32 (spec §5: the record carries it) -------------
 * bitwise, no table, running form: crc32(a||b) =
 * ~update(update(~0,a),b).  592 words once per apply - a one-shot cost,
 * and it keeps the .so text small. */
static unsigned int khw_crc_update(unsigned int crc, const void *data, size_t len)
{
    const unsigned char *p = data;
    while (len--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}

/* ---------------- the FIR table-transaction ops ------------------------- */

/* the sysfs write: the whole record in ONE write; the kernel validates
 * header/ABI/length/CRC at write() time - a REJECTED record fails the
 * write itself (nothing ran); a landed write's transaction verdict
 * comes from fir_status. */
static int khw_write_req(const struct dpsmod_fir_req *req)
{
    FILE *f = fopen(DPSMOD_FIR_SYSFS_ROOT "/fir_apply", "wb");
    if (!f) return -1;                          /* node missing: NOTHING ran */
    size_t n = fwrite(req, 1, sizeof *req, f);
    int io_err = ferror(f);
    int close_rc = fclose(f);
    if (close_rc != 0) return -1;               /* the write() REJECTED the
                                                 * record (magic/abi/flags/
                                                 * crc) or failed to land:
                                                 * nothing verifiably ran */
    if (n != sizeof *req || io_err) return -2;  /* reached the kernel - MAY
                                                 * have run partially: the
                                                 * caller MUST reconcile */
    return 0;
}

/* the personality payload: fir_tab[] is the shipped dispatch (index 1..6,
 * libdpsmod_trace.c / fir_tables.inc); fir_stage2 uploads unchanged with
 * every personality (the loader contract, report §26.3). */
static int khw_fir_apply_seq(void *ctx, int which)
{
    (void)ctx;
    struct dpsmod_fir_req req;
    struct khw_status st;
    memset(&req, 0, sizeof req);
    req.magic = DPSMOD_FIR_MAGIC;
    req.abi = DPSMOD_FIR_ABI;
    req.stage1_words = DPSMOD_FIR_STAGE1_WORDS;
    req.stage2_words = DPSMOD_FIR_STAGE2_WORDS;
    if (which == 0) {
        /* the Standard close: the disengage folds into the same request
         * (spec §5) - the kernel reloads the STOCK tables (its own staged
         * copy) and restores unity; payload + crc are zeros */
        req.flags = DPSMOD_FIR_F_REVERT;
        req.crc32 = 0;
        req.personality_id = 0;
    } else if (which >= 1 && which <= 6 && fir_tab[which]) {
        req.flags = DPSMOD_FIR_F_APPLY;
        /* the kernel cannot identify a table by image - NAME it (§29.13:
         * the residual the legacy reg-37 readback could not close) */
        req.personality_id = which;
        memcpy(req.stage1, fir_tab[which], sizeof req.stage1);
        memcpy(req.stage2, fir_stage2, sizeof req.stage2);
        /* crc32 over stage1||stage2 (the header's payload definition) */
        req.crc32 = ~khw_crc_update(khw_crc_update(0xFFFFFFFFu,
                                                   req.stage1, sizeof req.stage1),
                                    req.stage2, sizeof req.stage2);
    } else {
        return -1;
    }
    int rc = khw_write_req(&req);
    if (rc != 0) return rc;
    /* the transaction verdict comes from the STATUS, never from logs */
    if (khw_status_read(&st) != 0 || !st.have) return -2;
    if (st.last_error != 0 || !st.volumes_restored) return -2;
    if (which == 0) return (st.active == 0) ? 0 : -2;
    return (st.active == 1 && st.personality == which) ? 0 : -2;
}

/* CONCLUSIVE verifies - the kernel names the table (§29.13 residual closed) */
static int khw_fir_verify_engaged(void *ctx, int which)
{
    (void)ctx;
    struct khw_status st;
    if (khw_status_read(&st) != 0 || !st.have) return -1;
    return (st.active == 1 && st.personality == which && st.reg37 == 5) ? 0 : -1;
}

static int khw_fir_verify_disengaged(void *ctx)
{
    (void)ctx;
    struct khw_status st;
    if (khw_status_read(&st) != 0 || !st.have) return -1;
    if (st.active != 0) return -1;
    /* Standard-with-saved-NOS legitimately ends at the KERNEL's stock NOS
     * (reg37 == 5, no custom table) - the backend owns the saved==7
     * exception, exactly like the legacy verify (audio_hw.h) */
    int saved = orig_get ? orig_get(33) : -1;
    if (saved == 7) return (st.reg37 == 5) ? 0 : -1;
    return (st.reg37 == 0) ? 0 : -1;
}

static int khw_read_observed(void *ctx, struct audio_observed *obs)
{
    (void)ctx;
    memset(obs, 0, sizeof *obs);
    struct khw_status st;
    if (khw_status_read(&st) != 0 || !st.have) {
        obs->reg37 = -1;
        obs->engaged = -1;
        obs->table_unverified = 1;
        obs->shape_bits = -1;
        return 0;
    }
    obs->reg37 = st.reg37;
    if (st.active == 1 && st.personality >= 1 && st.personality <= 6) {
        obs->engaged = st.personality;   /* NAMED - the residual is closed */
        obs->table_unverified = 0;
    } else if (st.active == 0 && st.reg37 == 0) {
        obs->engaged = 0;                /* verified Standard */
        obs->table_unverified = 0;
    } else if (st.active == 0 && st.reg37 == 5) {
        obs->engaged = 0;                /* stock NOS engaged (the saved-7
                                          * shape): Standard the row, not a
                                          * custom personality */
        obs->table_unverified = 0;
    } else {
        obs->engaged = -1;
        obs->table_unverified = 1;
    }
    obs->shape_bits = -1;               /* v1 status does not report reg 7
                                          * (the minimum field set);
                                          * legacy reports -1 too */
    return 0;
}

/* ---------------- selection ---------------- */

static struct audio_hw_ops khw_ops;      /* the clone, filled at detect */
static const struct audio_hw_ops *khw_selected;
static int khw_ready;

const struct audio_hw_ops *audio_hw_detect(void)
{
    if (!khw_ready) {
        struct khw_status st;
        if (khw_status_read(&st) == 0 && st.have && st.abi == DPSMOD_FIR_ABI) {
            khw_ops = audio_hw_legacy_ops;      /* row/DF/boot/data33 stay
                                                 * the legacy adapters */
            khw_ops.fir_apply_seq = khw_fir_apply_seq;
            khw_ops.fir_verify_engaged = khw_fir_verify_engaged;
            khw_ops.fir_verify_disengaged = khw_fir_verify_disengaged;
            khw_ops.read_observed = khw_read_observed;
            khw_transport = "kernel-abi1";
            khw_selected = &khw_ops;
            khw_ready = 1;
            return &khw_ops;
        }
        /* no node / an ABI mismatch: the legacy table ITSELF (the
         * transition period - nothing is overridden) */
        khw_transport = "legacy";
        khw_selected = &audio_hw_legacy_ops;
        khw_ready = 1;
        return &audio_hw_legacy_ops;
    }
    return khw_selected;
}
