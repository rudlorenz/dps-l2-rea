/* keymap_ids.h — the ONE shared constant set of the 207 keymap pair flip
 * (report §33.6): the read() hook (libdpsmod/keymap.inc, the fallback) and the
 * uinput daemon (keymapd.c, the primary) must agree on the virtual
 * device's MAGIC input_id so the hook can recognize the daemon's virtual
 * fd via EVIOCGID and go PASSIVE on it (the daemon already translated;
 * a second translation through the same km_map[] would corrupt the
 * stream).  The daemon also carries the hook-side complement in
 * kd_scan_real(): it never grabs a virtual device it did not create -
 * the magic id is symmetric.
 *
 * Both TUs include this file; do not fork the values.  The wall's
 * keymapd battery and the scale harness both compile against the real
 * headers, so a divergence fails the gates.
 */
#ifndef DPSMOD_KEYMAP_IDS_H
#define DPSMOD_KEYMAP_IDS_H

/* the magic input_id of the daemon's virtual "gpio-keys" device:
 * vendor 'KM' (0x4B4D), product 1 - no real Ingenic gpio-keys device
 * carries this pair, and the daemon's EVIOCGID probe skips any device
 * that does (a second daemon instance never re-grabs the first's). */
#define KMID_VENDOR  0x4B4D
#define KMID_PRODUCT 0x0001

/* the daemon-liveness marker: keymapd HOLDS an exclusive flock on this
 * file for its lifetime (open at pipeline-own time, unlinked on every
 * exit path); the hook probes it non-blocking - EWOULDBLOCK means the
 * daemon is ALIVE and owns the pipeline (the hook stays passive on
 * translation), an acquirable lock means a stale/crashed daemon (the
 * hook is the active translator again).  A plain presence check cannot
 * tell a live daemon from a crashed one's leftover file; the flock
 * releases with the last fd.  The path is each side's own MODDIR
 * (default /data/.dpsmod) - same default, separately overridable in
 * tests. */
#define KMID_MARKER_NAME "keymapd.on"

#endif
