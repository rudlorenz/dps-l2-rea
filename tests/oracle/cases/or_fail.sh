#!/bin/sh
# conformance case or_fail — `A || B` where A FAILS and B succeeds: real
# dash runs A then B and the script exits 0 (B carried it); the
# mini-shell runs both too (trace matches) but the waitpid STATUS SEAM
# reports the failure rc for the whole script.  EXPECTED FAILURE in the
# Phase-0 ledger (the per-script vs per-command status class).
T=/tmp/dps-harness-mod/es9038_test
amixer -q cset name='ES9038_PRO Digital Filter' 10 || amixer -q cset name='ES9038_PRO IIR Bandwidth' 9
