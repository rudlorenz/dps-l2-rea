#!/bin/sh
# conformance case dmesg_pipe — the readback pipeline.  Phase 0 compares
# control flow only: both sides record exactly one `dmesg` (grep/tail are
# real system tools on the dash side, unlogged by design; the mini-shell
# folds them into its dmesg verb).  The redirected FILE CONTENTS are not
# compared by the conformance oracle — the fir-shell gate owns stream
# fidelity, and the qemu fake-dmesg owns semantics.
T=/tmp/dps-harness-mod/es9038_test
dmesg | grep -a 'index:37' | tail -n 1 > /tmp/dps-harness-mod/fir37
