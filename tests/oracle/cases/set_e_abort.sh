#!/bin/sh
# conformance case set_e_abort — `set -e` plus a MID-SCRIPT failure: real
# dash aborts at the failing command (later commands never run); the
# mini-shell treats `set ` as a no-op and runs everything.  EXPECTED
# FAILURE in the Phase-0 ledger (the set -e defect).
set -e
T=/tmp/dps-harness-mod/es9038_test
usleep 1000
amixer -q cset name='ES9038_PRO Digital Filter' 10
echo "16 0xff" > $T
