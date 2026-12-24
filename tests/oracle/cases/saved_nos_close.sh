#!/bin/sh
# conformance case saved_nos_close — the GATED cset-8 close fallback
# (libdpsmod line ~2036, report §29.13): while the kernel table is dirty,
# the cave cset must not run, so the close is `cset 8 || cset 9+iir` —
# cset 8 is refused on a latched dirty table and the IIR cave carries the
# volume restore.  The `||` is the KNOWN both-sides defect on a REAL
# emitted line — EXPECTED FAILURE in the Phase-0 ledger.
set -e
T=/tmp/dps-harness-mod/es9038_test
echo "37 0x05" > $T
amixer -q cset name='ES9038_PRO Digital Filter' 8 || amixer -q cset name='ES9038_PRO IIR Bandwidth' 13
