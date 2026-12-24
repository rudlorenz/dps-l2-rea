#!/bin/sh
# conformance case or_success — `A || B` where A SUCCEEDS: real dash runs
# only A; the mini-shell (fake_sh_run) runs BOTH alternatives.  EXPECTED
# FAILURE in the Phase-0 ledger (the per-command status defect).
T=/tmp/dps-harness-mod/es9038_test
amixer -q cset name='ES9038_PRO Digital Filter' 10 || amixer -q cset name='ES9038_PRO IIR Bandwidth' 9
