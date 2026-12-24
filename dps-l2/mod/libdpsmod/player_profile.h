/*
 * player_profile.h — the versioned V1.3 hiby_player profile (build 207).
 * ONE source for every hiby_player fact the mod depends
 * on: the gp base, the GOT slots, the framework function/object
 * addresses, the widget record, and the whole-binary FINGERPRINT the
 * constructor validates before touching anything.
 *
 * History: these constants lived as scattered #defines and inline
 * literals in libdpsmod_trace.c.  They moved here verbatim (same names,
 * same tokens), so the shipped .so is byte-identical — the profile is a
 * pure re-home.  The constructor gate itself is behind the
 * DPSMOD_UI_V2 seam (compiled out of the shipped build until the 207
 * pair flips it on).
 *
 * Consumers:
 *   - libdpsmod_trace.c (the definitions below)
 *   - tests/player_profile_check.py (parses the size, the sentinel
 *     table and the patch tables, and validates every {addr, word}
 *     against the extracted stock player binary — run by the firmware
 *     audit against the real fixture; `--header-only` runs the
 *     source-consistency half on its own for the wall).
 *
 * The binary the profile pins (dps-l2/analysis/V1.3/rootfs/usr/bin/
 * hiby_player, == the player shipped in every pair image since):
 *   ELF 32-bit LSB, MIPS32 rel2, non-PIE, cpic; loads at 0x400000.
 */
#ifndef DPSMOD_PLAYER_PROFILE_H
#define DPSMOD_PLAYER_PROFILE_H

/* ------------------------------------------------------------------ */
/* identity + fingerprint */

#define PP_PLAYER_NAME  "hiby_player"          /* the /proc/self/exe marker */
#define PP_PLAYER_BUILD "V1.3"
#define PP_PLAYER_SIZE  3914474u                /* the exact stock ELF size */
#define PP_PLAYER_BASE  0x400000u               /* the exec LOAD segment */

struct pp_sentinel { uint32_t addr, word; const char *what; };

/*
 * The fingerprint: fixed words the mod's machinery must find EXACTLY
 * where it expects them.  The size pins the build; these pin the
 * internals.  Each entry is (address, expected 32-bit word, what it
 * is).  The words are the ORIGINAL stock values - the ones the patch
 * tables verify before writing, the GOT slot contents the label hooks
 * read, and the widget record word the ENTER routing pokes.
 */
#define PP_SENTINELS {                                                        \
    { 0x701318, 0x4a6600, "widget record fn word (row1 handler)" },          \
    { 0x4a6868, 0x3c108000, "filter toggle lui s0,0x8000" },                 \
    { 0x48a54c, 0x2c820007, "system_if_set_digital_filter sltiu" },          \
    { 0x4908fc, 0x8c5e0000, "lg_timer_deal base word" },                     \
    { 0x42d75c, 0x8e020a58, "reel frame-step block head" },                  \
    { 0x687a9c, 0x6f697067, "the rodata gpio-keys string head" },          \
    { 0x4a6214, 0x2e420009, "row-create sltiu bound 9" },                     \
    { 0x4a5c00, 0x3c1c002d, "the play-settings row-create dispatcher head" }, \
}
#define PP_SENTINELS_N 8

/* ------------------------------------------------------------------ */
/* gp + GOT (the label-hook route) */

#define GP 0x772060u                   /* hiby_player gp (non-PIE, cpic) */
#define GP_APP 0x772060u               /* the same base, as the framework map spells it */
#define GOT_DATA_GET (GP - 32344)      /* lg_system_data_get  0x4212c0 */
#define GOT_SET_TV   (GP - 30948)      /* lg_lv_set_textview  0x41fa40 */

/* ------------------------------------------------------------------ */
/* the settings screen's widget record (the ENTER routing) */

#define PP_WIDGET_RECORD      0x701310u        /* {0x38, 0x127cc, 0x4a6600, 0x704} */
#define PP_WIDGET_RECORD_FN   0x701318u        /* the record's function word */
#define PP_WIDGET_RECORD_FN_ORIG 0x4a6600u     /* the stock row-1 click handler */
#define PP_ROW1_HANDLER       0x4a6600u         /* the stock interceptor (row 1) */

/* ------------------------------------------------------------------ */
/* framework functions and objects (the picker/dialog machinery) */

#define TR_CREATE_OBJ 0x45b240          /* lg_create_object */
#define TR_VGROUP_STR 0x6815c8          /* "lg_viewgroup" */
#define TR_GET_CHILD  0x4769a0          /* lg_viewgroup_get_child_view */
#define TR_STK_CASES  0x695274          /* the stock click case table: table[row] */
#define TR_EXIT_STUB  0x4a6688          /* the click handler's return-0 epilogue */

#define TR_DATA_SET 0x4209c0               /* lg_system_data_set */
#define TR_ROW_BOUND 0x4a6214              /* sltiu v0,s2,9 inside the row-create */
#define TR_ROW_BOUND_9 0x2e420009           /* the stock instruction word */
#define TR_ROW_BOUND_0 0x2e420000           /* sltiu v0,s2,0 - never true */
#define TR_SET_CONTENT 0x457e80            /* lg_activity_set_content_view: the
                                             * stock "Up..." case ends here */

#define PP_LV_ROW_CREATE 0x4a5c00          /* the play-settings row-create
                                           * dispatcher, installed by the
                                           * screen's on_create (0x4a7020)
                                           * into the listview's +0x98 slot -
                                           * the STRUCTURAL identity of the
                                           * play-settings listview (no
                                           * English label match) */

#define LG_IMAGE_LOAD      0x45e5e0    /* (path, 0): path mode -> bitmap    */
#define LG_IMAGE_UNLOAD    0x45e660    /* (bitmap)                          */
#define LG_VW_SET_BG       0x476320    /* (view, bitmap)                     */
#define LG_VW_ADD_VIEW     0x476c20    /* (viewgroup, view)                 */
#define LG_VW_SET_VISIBLE  0x476680    /* (view, on) - bit1 of view+0x4c     */
#define LG_VW_REDRAW       0x4762c0    /* (view)                            */
#define LG_VW_RANGE2       0x4764c0    /* (view, x, y, w, h)                */
#define LG_DLG_SET_TIMEOUT 0x477580    /* (dialog, ms)                      */
#define LG_DLG_MSG_STR     0x680c6c    /* "lg_dialog_msg"                   */
#define LG_IMAGEVIEW_STR   0x680680    /* "lg_imageview"                    */
#define LG_TEXTVIEW_STR    0x680664    /* "lg_textview"                    */
#define LG_RING_PRED       0x472120    /* the stock dialog ring predicate   */

#endif /* DPSMOD_PLAYER_PROFILE_H */
