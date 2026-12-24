#!/bin/sh
# conformance case readback_chain — the settings-readback one-liner shape
# (libdpsmod line ~1235, byte-for-byte incl. the `;` without a space):
# the read-trigger `echo 7 > $T` (a bare register number — the node
# channel records `noderead 7`) chained with the dmesg harvest pipeline.
# The mini-shell must split the `;` chain and model both halves.
T=/tmp/dps-harness-mod/es9038_test
echo 7 > $T;dmesg | tail -n 5 >> /tmp/dps-harness-mod/dpsmod.log
