#!/bin/sh
# conformance case set_e_clean — `set -e` with NO failure: dash and the
# mini-shell agree (the switch itself costs nothing; only its abort
# behavior diverges, see set_e_abort).
set -e
T=/tmp/dps-harness-mod/es9038_test
usleep 1000
amixer -q cset name='ES9038_PRO Digital Filter' 10
