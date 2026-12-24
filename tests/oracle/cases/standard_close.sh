#!/bin/sh
# conformance case standard_close — Standard's close (libdpsmod
# fir_write_script, report §29.13 round 3): the SAVED Digital Filter
# shape's cset (mixer_of[data33] — 10 here), then the IIR cave's volume
# restore.  A plain sequence: both sides must agree exactly.
T=/tmp/dps-harness-mod/es9038_test
echo "37 0x00" > $T
amixer -q cset name='ES9038_PRO Digital Filter' 10
amixer -q cset name='ES9038_PRO IIR Bandwidth' 13
