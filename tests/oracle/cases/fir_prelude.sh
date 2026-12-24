#!/bin/sh
# conformance case fir_prelude — the representative fir.sh prelude shape
# (libdpsmod fir_write_script): shebang, header comment, set -e, T=, the
# volume mutes, the `usleep 200000 2>/dev/null || sleep 1` rail wait, and
# the closing volume-restore cset.  The `||` line is the KNOWN both-sides
# defect on a REAL emitted line — EXPECTED FAILURE in the Phase-0 ledger.
# The redirect (`2>/dev/null`) is shell syntax: the trace records the argv
# `usleep 200000`, matching the stub's log.
set -e
T=/tmp/dps-harness-mod/es9038_test
echo "16 0xFF" > $T
echo "17 0xFF" > $T
usleep 200000 2>/dev/null || sleep 1
amixer -q cset name='ES9038_PRO Digital Filter' 10
