/* dpsmod_fir_abi.h — build 207, Phase 3 / WS2 (the target kernel ABI).
 *
 * The shared kernel/userspace record for the kernel-owned FIR transaction
 * interface (the patch group FIR_KTXN).  ONE copy: the kernel patch source
 * and the userspace backend (audio_hw_kernel.c) both include this file, so
 * the ABI can never drift between the two sides.
 *
 * Transport: sysfs binary attributes on the driver device.  The nodes
 * are created on the codec's i2c-device kobject (the probe hook retargets
 * the stock sysfs_create_file call), so they land in the SAME directory
 * as the stock es9038_test node: DPSMOD_FIR_SYSFS_ROOT defaults to that
 * path (device-confirmed at the device milestone; overridable at
 * build time so the harness can point the mod's ABI backend at the fake
 * ABI model).
 *
 * Endianness/layout: little-endian, target-word-size natural alignment,
 * NO implicit padding (u32,u16,u16,u32,u32,u32,u32 then the i32 arrays - every
 * member 4-aligned, sizeof == 600).  The kernel reads the WHOLE record in
 * one write; a short/oversized write is rejected (unknown flags too).
 * personality_id: the KERNEL cannot identify a table by its image (it has
 * no copy of the userspace personality dispatch) - userspace NAMES the
 * personality it applies (1..6; 0 for REVERT), and fir_status reports it
 * back.  This is what closes the §29.13 identity residual on the ABI path.
 *
 * ONE apply node - the REVERT flag folds the disengage into fir_apply (the
 * reconciler's "apply unity + disengage" is just another request); there is
 * NO separate revert node.  Userspace never parses kernel logs: the result
 * of every transaction is read back from fir_status.
 *
 * Userspace selection contract (the selection rule): the kernel
 * backend activates ONLY when fir_status reports the expected ABI; a
 * missing node or an ABI mismatch falls back to audio_hw_legacy for the
 * transition period, with one clear status line (fir_transport=...).
 */
#ifndef DPSMOD_FIR_ABI_H
#define DPSMOD_FIR_ABI_H

#define DPSMOD_FIR_MAGIC          0x44464952u   /* "DFIR" */
#define DPSMOD_FIR_ABI            1u
#define DPSMOD_FIR_STAGE1_WORDS   128u
#define DPSMOD_FIR_STAGE2_WORDS   16u

/* the request flags (reject anything else) */
#define DPSMOD_FIR_F_APPLY        0x0001u       /* upload + engage payload   */
#define DPSMOD_FIR_F_REVERT       0x0002u       /* disengage + restore unity;
                                                * payload IGNORED (zeros)    */

#ifndef DPSMOD_FIR_SYSFS_ROOT
#define DPSMOD_FIR_SYSFS_ROOT     "/sys/devices/platform/jz-i2c.1/i2c-1/1-0048"
#endif

struct dpsmod_fir_req {
    unsigned int magic;                       /* DPSMOD_FIR_MAGIC           */
    unsigned short abi;                       /* DPSMOD_FIR_ABI              */
    unsigned short flags;                     /* F_APPLY / F_REVERT          */
    unsigned int stage1_words;                /* DPSMOD_FIR_STAGE1_WORDS    */
    unsigned int stage2_words;                /* DPSMOD_FIR_STAGE2_WORDS    */
    unsigned int crc32;                       /* over stage1||stage2 words   */
    unsigned int personality_id;              /* 1..6 APPLY, 0 REVERT - the
                                              * kernel reports it back       */
    int stage1[DPSMOD_FIR_STAGE1_WORDS];     /* Q31, LSB-word-first         */
    int stage2[DPSMOD_FIR_STAGE2_WORDS];
};

/* fir_status - read-only snapshot, one key=value per line (BusyBox-friendly
 * text; a binary status node adds nothing a text one cannot say).  The
 * listed fields are the v1 minimum; the kernel may append more keys.
 *   abi=              the ABI the driver speaks (missing file = no driver)
 *   active=           0|1 - a CUSTOM table is engaged
 *   personality_id=   0 (none) or the userspace personality index 1..6
 *                     the kernel NAMES the table - this closes the §29.13
 *                     residual legacy reg-37 readbacks could not
 *   reg37=            the live engagement register value
 *   table_crc=        crc32 of the ACTIVE custom table (0 = none)
 *   last_error=       0 or -errno of the last failed apply step
 *   volumes_restored= 0|1 - the eight-volume restore result of the last txn
 *   generation=       the kernel transaction counter (monotonic)
 *
 * The status line keys the userspace backend parses: */
#define DPSMOD_FIR_S_ABI              "abi="
#define DPSMOD_FIR_S_ACTIVE            "active="
#define DPSMOD_FIR_S_PERSONALITY       "personality_id="
#define DPSMOD_FIR_S_REG37             "reg37="
#define DPSMOD_FIR_S_TABLE_CRC         "table_crc="
#define DPSMOD_FIR_S_LAST_ERROR        "last_error="
#define DPSMOD_FIR_S_VOLUMES_RESTORED  "volumes_restored="
#define DPSMOD_FIR_S_GENERATION        "generation="

/* the layout is ABI, not suggestion: pinned at compile time on every
 * side that compiles C against this header (the kernel cave assembles
 * the same offsets by hand - the patcher's battery decodes them back) */
#define DPSMOD_FIR_REQ_SIZE  600
_Static_assert(sizeof(struct dpsmod_fir_req) == DPSMOD_FIR_REQ_SIZE,
               "the FIR record layout drifted");

#endif /* DPSMOD_FIR_ABI_H */
