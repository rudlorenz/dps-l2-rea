#!/bin/sh
# conformance case plain_seq — a no-failure sequence: usleep, echo-to-node
# writes, one amixer cset.  Both sides must agree exactly (the green
# baseline: the mini-shell's vocabulary parse is faithful when no control
# flow is involved).
T=/tmp/dps-harness-mod/es9038_test
usleep 1000
echo "16 0xff" > $T
echo "37 0x05" > $T
amixer -q cset name='ES9038_PRO Digital Filter' 10
