#!/bin/sh
# the sh_subscript fixture: a small emitted-script shape (a couple of node
# writes + the closing cset).  Staged to /tmp/dps-harness-mod/inner.sh by
# the oracle runner before both sides run; NOT a case (the runner is
# table-driven, so living in fixtures/ keeps it out of the case set).
T=/tmp/dps-harness-mod/es9038_test
echo "16 0x1A" > $T
amixer -q cset name='ES9038_PRO Digital Filter' 10
