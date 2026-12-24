#!/bin/sh
# conformance case sh_subscript — the script-file form: the mod applies
# fir.sh via `sh <path>` (libdpsmod: sh("sh " MODDIR "/fir.sh")), and the
# mini-shell's fake_sh_run reads and interprets the file.  The inner
# script (staged by the runner from cases/fixtures/ — the cases dir is a
# read-only store path under nix) carries its own T= line, so both sides
# execute it identically.
sh /tmp/dps-harness-mod/inner.sh
