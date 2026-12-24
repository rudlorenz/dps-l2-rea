# The scale-dialog regression harness (tests/scale_harness.c):
# the real libdpsmod source run under qemu-mipsel against a fake
# litegui framework mapped at the real hiby_player addresses.
# Built and validated with the SAME zig toolchain as the shipped
# libdpsmod.so (the fwbuild devshell's pkgs.zig).
#
#   nix flake check                                  # runs it
#   nix build .#checks.x86_64-linux.scale-harness    # the check alone
#   nix run .#scale-harness                          # build + run, log to stdout
#
# The harness is the regression gate for every future change to the
# settings-v1.1 dialog block (report §29.6): a slot-call bug of the
# 2026-12-16 crash class (calling the slot ADDRESS as code) fails the
# check with a SIGSEGV inside qemu.
{
  perSystem =
    { pkgs, ... }:
    let
      scale-harness = pkgs.runCommand "scale-harness"
        {
          nativeBuildInputs = [ pkgs.zig ];
        }
        ''
          # -I lets the harness #include "libdpsmod_trace.c", which
          # itself #includes keymap.inc from the same directory. The
          # path literals stay inside the flake source (git-tracked).
          export ZIG_GLOBAL_CACHE_DIR=$(mktemp -d)
          export ZIG_LOCAL_CACHE_DIR=$(mktemp -d)
          mkdir -p $out/bin
          zig cc -target mipsel-linux-musleabihf -mcpu=mips32r2 -Os -static \
            -Wl,--image-base=0x12000000 \
            -I ${../dps-l2/mod/libdpsmod} -I ${../dps-l2/mod/keymapd} \
            ${../tests/scale_harness.c} -ldl -o $out/bin/scale-harness
        '';
      # The real scrobbler sources built static for MIPS (musl) with the
      # test-only constants + SD-mount marker seam, for the qemu check.
      # Uses the same zig target as scale-harness.
      scrobbler-mips = pkgs.runCommand "scrobbler-mips"
        {
          nativeBuildInputs = [ pkgs.zig ];
        }
        ''
          export ZIG_GLOBAL_CACHE_DIR=$(mktemp -d)
          export ZIG_LOCAL_CACHE_DIR=$(mktemp -d)
          mkdir -p $out/bin
          zig cc -target mipsel-linux-musleabihf -mcpu=mips32r2 -Os -static \
            -I ${../dps-l2/mod/scrobbler} \
            -DSCROBBLED_TEST -DSCROBBLE_MS=3000 -DSAMPLE_MS=500 \
            -DHOUSE_MS=200 -DHOUSE_IDLE_MS=1000 -DBUSY_RETRY_MS=100 \
            -DRETRY_MS=400 -DMIRROR_MS=800 -DPROBE_MS=8000 \
            ${../dps-l2/mod/scrobbler}/scrobbled.c \
            ${../dps-l2/mod/scrobbler}/minisql.c \
            ${../dps-l2/mod/scrobbler}/tags.c \
            -o $out/bin/scrobbled
        '';
    in
    {
      # The MIPS harness binary (static, musl): also usable by hand,
      #   nix run .#scale-harness   (runs it under qemu, see below)
      packages.scale-harness = scale-harness;
      packages.scrobbler-mips = scrobbler-mips;

      # The regression check: run under qemu-mipsel; a non-zero exit
      # (e.g. the crash class) or a missing ALL CHECKS PASSED fails
      # the build. `nix flake check` runs it with everything else.
      checks.scale-harness = pkgs.runCommand "scale-harness-check"
        {
          nativeBuildInputs = [ pkgs.qemu ];
        }
        ''
          ${pkgs.qemu}/bin/qemu-mipsel ${scale-harness}/bin/scale-harness > $out
          grep -q "ALL CHECKS PASSED" $out
        '';

      # 207 Phase 6: the SAME full harness suite built and
      # run under the DPSMOD_UI_V2 seam arm.  The structural
      # play-settings identification (listview+0x98 == the row-create
      # dispatcher PP_LV_ROW_CREATE - what on_create installs; no
      # English "Up" label, so localized UIs work) must be
      # behaviorally identical to the shipped label match across
      # EVERY scenario.  The fake screen seeds the slot in
      # fw_build_screen, modeling the real on_create (0x4a7020).  This
      # is also the compile-and-behave gate for the whole UI seam arm
      # (the constructor fingerprint gate included - it compiles in
      # here but stays behind the player-name check in every host run).
      checks.scale-harness-ui-v2 = pkgs.runCommand "scale-harness-ui-v2-check"
        {
          nativeBuildInputs = [ pkgs.zig pkgs.qemu ];
        }
        ''
          export ZIG_GLOBAL_CACHE_DIR=$(mktemp -d)
          export ZIG_LOCAL_CACHE_DIR=$(mktemp -d)
          zig cc -target mipsel-linux-musleabihf -mcpu=mips32r2 -Os -static \
            -Wl,--image-base=0x12000000 \
            -I ${../dps-l2/mod/libdpsmod} -I ${../dps-l2/mod/keymapd} -DDPSMOD_UI_V2 \
            ${../tests/scale_harness.c} -ldl -o $PWD/scale-harness-v2
          ${pkgs.qemu}/bin/qemu-mipsel $PWD/scale-harness-v2 > $out
          grep -q "ALL CHECKS PASSED" $out
        '';

      # scrobbled 1.7 (build 206r4) semantic + unit gate: the daemon run
      # on the host with fast constants against a real SQLite DB + fake
      # interrupt/SD-marker files, plus unit_fixtures.py -> host_unit
      # (tags/length/minisql formats and malformed inputs).  Covers the
      # inotify event path, watchdog-only detection without double
      # scrobbling, 30 s rule, pause accounting, polling fallback,
      # legacy timed/timeless pending delivery with header-once append,
      # SD mount/remove/reinsert, SD write failure retention, journal
      # busy retry, DB replacement watch re-arm, missing->created DB,
      # internal-log trim, status rotation/mirror, source greps for the
      # removed clock/1.3 machinery, settime.txt ignored, -c/-n rejected
      # and SIGTERM clean stop (scrobbler_spec §3.7).
      checks.scrobbler-host = pkgs.runCommand "scrobbler-host-check"
        {
          nativeBuildInputs = [ pkgs.gcc pkgs.python3 ];
        }
        ''
          # the whole scrobbler dir (the script cds to its own directory
          # and compiles the sources + fixtures next to it)
          bash ${../dps-l2/mod/scrobbler}/host_test.sh > $out
          grep -q "ALL SCROBBLER HOST CHECKS PASSED" $out
        '';

      # The MIPS/qemu scrobbler gate: the real sources cross-built static
      # with zig and driven under qemu-mipsel through the core inotify ->
      # scrobble -> timeless log pipeline, the watchdog-only event path
      # (exactly one entry), removed-clock string checks, -c rejection
      # and SIGTERM clean stop.  Complements the host lane with the
      # target libc/struct/endianness paths (qemu-user maps inotify).
      checks.scrobbler-mips = pkgs.runCommand "scrobbler-mips-check"
        {
          nativeBuildInputs = [ pkgs.bash pkgs.python3 pkgs.qemu ];
          SCROBBLED_BIN = "${scrobbler-mips}/bin/scrobbled";
          QEMU_MIPSEL = "${pkgs.qemu}/bin/qemu-mipsel";
        }
        ''
          bash ${../tests/scrobbler_qemu.sh} > $out
          grep -q "ALL SCROBBLER MIPS CHECKS PASSED" $out
        '';

      # Init-script semantic tests (S92/S93/S89adb/S95 + hiby_player.sh):
      # the real scripts run UNMODIFIED under dash inside a sandbox root -
      # their absolute device paths are rebased to the root (a guard fails
      # if any device path survives the rebase), the device binaries are
      # stubs at the rebased paths, and pidof/killall/reboot/sleep are fake.
      # Asserted: the scrobble gate variants, the self-test stage skip, the
      # post-start liveness lines, S92's version reset (settings preserved,
      # diagnostics cleaned), the /data/mod + SD keymap migrations (the old
      # SD dpsmod/ left in place), adbon/adboff, S89adb's arm recipe, S95's
      # marker/trim/mirror, hiby_player.sh's stage/disable/crashcount
      # branches, and dash -n on every script.  No QEMU, no device.
      checks.init-scripts = pkgs.runCommand "init-scripts-check"
        {
          # procps: the battery's orphan guards/drain polls need ps - the
          # battery REFUSES to run blind without it (a ps-less sandbox made
          # the drain a no-op and the helper race flaked the gate)
          nativeBuildInputs = [ pkgs.bash pkgs.dash pkgs.coreutils pkgs.gnugrep pkgs.gnused pkgs.procps ];
          OVERLAY_DIR = "${../dps-l2/mod/overlay}";
        }
        ''
          bash ${../tests/init_scripts.sh} $PWD/root > $out
          grep -q "ALL INIT-SCRIPT CHECKS PASSED" $out
        '';

      # Generator/embed golden check: the FIR personality tables in
      # libdpsmod_trace.c vs gen_fir_personalities.py word-for-word, the
      # Q31 invariants (sum == 2^32 +- 2 ulp, |coef| < 1, idx 24 == 0),
      # and the upload protocol golden-compare (the --sh probe emitter vs
      # the .so's fir_write_script core: reg 32 = address, regs 33-36
      # LSB-first, reg 37 pulses - the S29.10 byte-register regression is
      # explicitly detected).  Source-only: both files are git-tracked.
      checks.fir-gen-golden = pkgs.runCommand "fir-gen-golden-check"
        {
          nativeBuildInputs = [ pkgs.python3 ];
          GEN = "${../dps-l2/mod/gen_fir_personalities.py}";
          TRACE = "${../dps-l2/mod/libdpsmod/libdpsmod_trace.c}";
          # 207 (§10.2): the six stage-1 tables live in the GENERATED include
          # (nix copies TRACE as a bare store file, so the .inc path cannot
          # be derived from it - pass it explicitly).
          INC = "${../dps-l2/mod/libdpsmod/fir_tables.inc}";
        }
        ''
          ${pkgs.python3}/bin/python3 ${../tests/fir_gen_check.py} > $out
          grep -q "ALL GENERATOR GOLDEN CHECKS PASSED" $out
        '';

      # repack_upt.py unit battery: the ISO image-surgery tool (member
      # replacement within the original allocation, both-endian size
      # fields, UPDATE.TXT md5 regeneration, refusal of oversized /
      # unknown members, determinism) against a hand-built minimal
      # ISO 9660 fixture - no LFS content needed.
      checks.repack-upt = pkgs.runCommand "repack-upt-check"
        {
          nativeBuildInputs = [ pkgs.python3 ];
          REPACK = "${../dps-l2/mod/repack_upt.py}";
        }
        ''
          ${pkgs.python3}/bin/python3 ${../tests/repack_upt_test.py} > $out
          grep -q "ALL REPACK CHECKS PASSED" $out
        '';

      # 207 Phase 1 step 1 (the state schema; specs/audio_state_spec.md §1/§3,
      # §8 row 1): the host unit battery for the PURE audio state layer
      # - schema/defaults/corruption/atomicity/legacy migration/display
      # resolution.  The implementation (dps-l2/mod/libdpsmod/audio_state.c)
      # is compiled into the test TU with DPSMOD_STATE_DIR pointed at a
      # fresh scratch dir; nothing shipped uses it yet (the caller
      # conversion comes with the reconciler steps).
      checks.audio-state = pkgs.runCommand "audio-state-check"
        {
          nativeBuildInputs = [ pkgs.zig ];
        }
        ''
          export ZIG_GLOBAL_CACHE_DIR=$(mktemp -d)
          export ZIG_LOCAL_CACHE_DIR=$(mktemp -d)
          mkdir -p $PWD/scratch
          zig cc -O1 -I ${../dps-l2/mod/libdpsmod} -I ${../dps-l2/mod/keymapd} -DDPSMOD_TEST \
            -DDPSMOD_STATE_DIR='"'$PWD/scratch'"' \
            ${../tests/audio_state_test.c} -o $PWD/audio_state_test
          $PWD/audio_state_test > $out
          grep -q "ALL AUDIO STATE CHECKS PASSED" $out
        '';

      # 207 Phase 1 step 2 (the reconciler; specs/audio_state_spec.md §4/§5,
      # §8 rows 2-4): the §5 failure-commit matrix against an in-memory
      # fake backend - the prev x requested x failure-point transitions,
      # the kept-prev fingerprint (incl. the §29.13 failed-cave table
      # residual), the boot retry budget / give-up / mid-window pick and
      # t+6 data33 adoptions, restart coherence, one-write-per-change.
      # The fake backend counts ops (never spawns): the process budget's
      # model-level anchor.
      # 207 Phase 2 (§10.1): the shared patch engine's structural battery -
      # group requires, validate-all-before-write, the no-dangling-branch
      # check, cross-part label resolution, the manifest, the double-patch
      # guard - against a synthetic gzip uImage (no LFS content needed).
      # The REAL patcher's byte-reproducibility stays gated by
      # tests/firmware_audit.sh section E.
      checks.kernel-patch = pkgs.runCommand "kernel-patch-check"
        {
          nativeBuildInputs = [ pkgs.python3 ];
          KMOD = "${../dps-l2/mod}";
          KP_HELPERS = "${../tests}";
        }
        ''
          ${pkgs.python3}/bin/python3 ${../tests/kernel_patch_check.py} > $out
          grep -q "ALL KERNEL PATCH CHECKS PASSED" $out
        '';

      # 207 Phase 2 (§10.3): the central versioning drift gate.  VERSION is
      # the one source of version truth; gen_version.py --check fails when
      # any consumer (.so VER, the About UI string, scrobbled's version,
      # S92's VER, the builder's regeneration step) drifts from it.
      checks.version = pkgs.runCommand "version-check"
        {
          nativeBuildInputs = [ pkgs.python3 ];
        }
        ''
          ${pkgs.python3}/bin/python3 ${../dps-l2/mod/gen_version.py} ${../dps-l2/mod} --check > $out
        '';

      checks.audio-reconcile = pkgs.runCommand "audio-reconcile-check"
        {
          nativeBuildInputs = [ pkgs.zig ];
        }
        ''
          export ZIG_GLOBAL_CACHE_DIR=$(mktemp -d)
          export ZIG_LOCAL_CACHE_DIR=$(mktemp -d)
          mkdir -p $PWD/scratch
          zig cc -O1 -I ${../dps-l2/mod/libdpsmod} -I ${../dps-l2/mod/keymapd} -DDPSMOD_TEST \
            -DDPSMOD_STATE_DIR='"'$PWD/scratch'"' \
            ${../tests/audio_reconcile_test.c} -o $PWD/audio_reconcile_test
          $PWD/audio_reconcile_test > $out
          grep -q "ALL AUDIO RECONCILE CHECKS PASSED" $out
        '';

      # Real-shell execution of the emitted fir.sh (tests/fir_shell_check.py
      # + tests/fir_script_dump.c): the REAL fir_write_script linked out of
      # the mod (mipsel static via zig, exactly the harness recipe - the mod
      # is MIPS-only by design; the dump runs under qemu and only writes the
      # scripts), then dash executes them natively against a FIFO node with
      # stub usleep/amixer.  Gated: the full node-write stream per
      # personality (875 writes: mutes = ALL EIGHT volume regs 16-23 (§29.13),
      # reg-32 address + regs 33-36 LSB-first data + reg-37 prog_we pulses,
      # 0x04/0x04/0x05 endings) and Standard's 9-write disengage, the production T= line (real /sys
      # node path; the seam build differs only in that line), and the
      # closing cset word-splitting (name='...' quotes are shell syntax -
      # amixer receives one name word).  This is the shell layer the
      # harness's mini-interpreter abstracts away (report S29.11).
      checks.fir-shell = pkgs.runCommand "fir-shell-check"
        {
          nativeBuildInputs = [ pkgs.zig pkgs.qemu pkgs.dash pkgs.python3 ];
        }
        ''
          export ZIG_GLOBAL_CACHE_DIR=$(mktemp -d)
          export ZIG_LOCAL_CACHE_DIR=$(mktemp -d)
          W=$PWD/work
          mkdir -p $W
          zig cc -target mipsel-linux-musleabihf -mcpu=mips32r2 -Os -static \
            -Wl,--image-base=0x12000000 -I ${../dps-l2/mod/libdpsmod} -I ${../dps-l2/mod/keymapd} \
            -DMODDIR="\"$W/firmod_test\"" -DTESTNODE="\"$W/firmod_test/node\"" \
            ${../tests/fir_script_dump.c} -ldl -o $W/dump_test
          zig cc -target mipsel-linux-musleabihf -mcpu=mips32r2 -Os -static \
            -Wl,--image-base=0x12000000 -I ${../dps-l2/mod/libdpsmod} -I ${../dps-l2/mod/keymapd} \
            -DMODDIR="\"$W/firmod_prod\"" \
            ${../tests/fir_script_dump.c} -ldl -o $W/dump_prod
          printf '#!/bin/sh\nexec ${pkgs.qemu}/bin/qemu-mipsel '$W'/dump_test "$@"\n' > $W/qtest
          printf '#!/bin/sh\nexec ${pkgs.qemu}/bin/qemu-mipsel '$W'/dump_prod "$@"\n' > $W/qprod
          chmod +x $W/qtest $W/qprod
          ${pkgs.python3}/bin/python3 ${../tests/fir_shell_check.py} \
            --dump-test $W/qtest --dump-prod $W/qprod --work $W \
            --dash ${pkgs.dash}/bin/dash \
            --trace ${../dps-l2/mod/libdpsmod/libdpsmod_trace.c} \
            --inc ${../dps-l2/mod/libdpsmod/fir_tables.inc} > $out
          grep -q "ALL FIR SHELL CHECKS PASSED" $out
        '';

      # 207 Phase 0: the conformance oracle.  Every case in
      # tests/oracle/cases runs through BOTH real dash (with the
      # tests/fakebin recording stubs, a FIFO node capturing the
      # echo-to-$T stream) and the scale harness's mini-shell
      # (conformance mode, qemu-mipsel), and the two sides are compared
      # per channel (commands, node writes, exit status).  GREEN iff the
      # set of divergent cases EQUALS tests/oracle/EXPECTED_FAILURES -
      # the KNOWN mini-shell defects (the `||`
      # both-sides, per-script status, no `set -e` abort).  A NEW
      # divergence or a fixed-but-ledgered case fails the check; Phase 1
      # empties the ledger as it replaces the fake-shell semantics.
      checks.oracle = pkgs.runCommand "oracle-check"
        {
          nativeBuildInputs = [ pkgs.python3 ];
        }
        ''
          ${pkgs.python3}/bin/python3 ${../tests/oracle/run_oracle.py} \
            --harness ${scale-harness}/bin/scale-harness \
            --qemu ${pkgs.qemu}/bin/qemu-mipsel \
            --dash ${pkgs.dash}/bin/dash \
            --cases ${../tests/oracle/cases} \
            --fakebin ${../tests/fakebin} \
            --ledger ${../tests/oracle/EXPECTED_FAILURES} \
            --work $PWD/oracle-work > $out
          grep -q "ORACLE SET MATCHES LEDGER" $out
        '';

      # Sanitizer battery (§29.11): the SAME full host scenario + unit run
      # (host_test.sh: 12 scenarios + the tag/length/minisql fixtures)
      # compiled and executed under -fsanitize=address,undefined.  minisql.c
      # and tags.c parse untrusted bytes (crafted DBs, corrupt/truncated
      # media) - this is the gate that would catch a memory bug before it
      # becomes a silent on-device daemon death.
      checks.scrobbler-asan = pkgs.runCommand "scrobbler-asan-check"
        {
          nativeBuildInputs = [ pkgs.gcc pkgs.python3 ];
          SCROBBLED_EXTRA_CFLAGS = "-fsanitize=address,undefined -fno-omit-frame-pointer -g";
        }
        ''
          bash ${../dps-l2/mod/scrobbler}/host_test.sh > $out
          grep -q "ALL SCROBBLER HOST CHECKS PASSED" $out
        '';

      # Warning/static-analyzer gate (§29.11): the production TUs must be
      # warning-clean on their REAL target.  The mod compiles for mipsel
      # with strict flags minus the DPSMOD_FINAL-noise categories (the
      # t0/st/cst locals exist only to feed L() logging that the final
      # build compiles out; the function-pointer casts are the deliberate
      # vmethod-trampoline pattern) - so format-string, uninitialized-use
      # and sign bugs still fail.  The scrobbler TUs additionally run gcc's
      # -fanalyzer.  No shipped binary changes: -fsyntax level checks only
      # (object to /dev/null).
      checks.warn-clean = pkgs.runCommand "warn-clean-check"
        {
          nativeBuildInputs = [ pkgs.zig pkgs.gcc pkgs.python3 ];
        }
        ''
          export ZIG_GLOBAL_CACHE_DIR=$(mktemp -d)
          export ZIG_LOCAL_CACHE_DIR=$(mktemp -d)
          echo "== the mod, mipsel, strict" > $out
          ${pkgs.zig}/bin/zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -c \
            -I ${../dps-l2/mod/libdpsmod} -I ${../dps-l2/mod/keymapd} \
            -Wall -Wextra -Werror -Wno-misleading-indentation \
            -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-parameter \
            -Wno-unused-function -Wno-unused-const-variable -Wno-cast-function-type-mismatch \
            ${../dps-l2/mod/libdpsmod/libdpsmod_trace.c} -o /dev/null \
            || { echo "libdpsmod_trace.c: warnings on the real target" >> $out; exit 1; }
          echo "  ok   libdpsmod_trace.c (mipsel -Wall -Wextra -Werror, final-noise -Wno'd)" >> $out
          # 207 Phase 6: the keymap daemon's PRODUCTION device layer (the
          # uinput/evdev ioctls, the 16-byte input_event static assert) -
          # no seam, the exact shipped flags.
          ${pkgs.zig}/bin/zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -c \
            -I ${../dps-l2/mod/keymapd} \
            -Wall -Wextra -Werror -Wno-misleading-indentation -Wno-unused-parameter \
            ${../dps-l2/mod/keymapd/keymapd.c} -o /dev/null \
            || { echo "keymapd.c: warnings on the real target" >> $out; exit 1; }
          echo "  ok   keymapd.c (mipsel -Wall -Wextra -Werror)" >> $out
          for f in scrobbled.c minisql.c tags.c; do
            ${pkgs.gcc}/bin/cc -c -O2 -Wall -Wextra -Werror -Wno-misleading-indentation \
              -fanalyzer ${../dps-l2/mod/scrobbler}/$f -o /dev/null \
              || { echo "$f: warnings/-fanalyzer findings" >> $out; exit 1; }
            echo "  ok   $f (host -Wall -Wextra -Werror -fanalyzer)" >> $out
          done
          ${pkgs.python3}/bin/python3 -m py_compile \
            ${../dps-l2/mod/gen_fir_personalities.py} \
            ${../dps-l2/mod/patch_kernel_v13.py} \
            ${../dps-l2/mod/repack_upt.py} \
            ${../dps-l2/mod/build_exp_upt.py} \
            ${../dps-l2/mod/build_c1_upt.py} \
            ${../dps-l2/mod/build_c1s_upt.py} \
            ${../dps-l2/mod/gen_settings_v1_words.py} \
            ${../dps-l2/mod/gen_scale_pngs.py} \
            ${../dps-l2/mod/gen_turntable_hd.py} \
            ${../dps-l2/mod/gen_version.py} \
            || { echo "python py_compile failed" >> $out; exit 1; }
          echo "  ok   the mod's python build tools parse" >> $out
          echo "ALL WARNING-STATIC CHECKS PASSED" >> $out
        '';

      # ShellCheck gate (§29.11): our overlay init scripts (NOT the
      # vendor's hiby_player.sh) must be shellcheck-clean as POSIX sh -
      # they run in busybox ash on the device.  The 206r2 pre-flash round
      # fixed what this found: the S93 '&>' bashism (busybox-compat-flag
      # dependent), unquoted wc -c/glob expansions, the bare-'done' echo
      # and an unchecked 'cd -'.
      checks.shellcheck = pkgs.runCommand "shellcheck-check"
        {
          nativeBuildInputs = [ pkgs.shellcheck ];
        }
        ''
          ${pkgs.shellcheck}/bin/shellcheck -s sh \
            ${../dps-l2/mod/overlay/etc/init.d/S38_00_dpsmod_reset} \
            ${../dps-l2/mod/overlay/etc/init.d/S89adb} \
            ${../dps-l2/mod/overlay/etc/init.d/S92_00_dpsmod} \
            ${../dps-l2/mod/overlay/etc/init.d/S93_scrobbled} \
            ${../dps-l2/mod/overlay/etc/init.d/S95_dpsmark} \
            ${../dps-l2/mod/overlay/sbin/adbserver.sh} \
            ${../dps-l2/mod/overlay/usr/lib/dpsmod.sh} > $out \
            || { echo "shellcheck findings in the overlay scripts" >> $out; exit 1; }
          echo "ALL SHELLCHECK CHECKS PASSED" >> $out
        '';

      # 207 Phase 6 (report §33.6): the keymap daemon battery.
      # keymapd.c compiled with -DKEYMAPD_TEST: the kernel device layer is
      # replaced by the test driver's fixtures (injectable event stream
      # with mid-stream file-mutation markers, recorded emit log,
      # scripted failures, fake clock), while the daemon's real logic
      # runs: map source-of-truth rules (SD mtime+size dedup, the 2 s
      # throttle, card reset + internal-copy unlink, card-less once-only
      # load), parser hardening (extra tokens, overlong lines, raw
      # codes), the lockout refusal (enter+return both disabled -> the
      # whole file is refused, previous map kept, internal copy not
      # overwritten), the create-before-grab startup ordering (any
      # pre-grab failure leaves the stock pipeline untouched), the
      # player-already-running restart guard, and translate/hold/drop
      # pump semantics incl. out-of-map codes.  Host lane here; the
      # target-arch lane is checks.keymapd-mips below.
      checks.keymapd-host = pkgs.runCommand "keymapd-host-check"
        {
          nativeBuildInputs = [ pkgs.gcc ];
        }
        ''
          W=$PWD/work
          mkdir -p $W
          ${pkgs.gcc}/bin/cc -O1 -Wall -Wextra -DKEYMAPD_TEST \
            -I ${../dps-l2/mod/keymapd} \
            -DKM_SD='"'$W/sdkeymap.txt'"' \
            -DKM_INT='"'$W/intkeymap.txt'"' \
            -DKD_LOG='"'$W/keymapd.log'"' \
            -DKD_MARKER='"'$W/keymapd.on'"' \
            ${../dps-l2/mod/keymapd/keymapd.c} \
            ${../tests/keymapd_test.c} -o $W/keymapd_test
          $W/keymapd_test $W > $out
          grep -q "ALL KEYMAPD CHECKS PASSED" $out
        '';

      # The same battery, cross-built static for mipsel with the SAME zig
      # target as the shipped binaries and run under qemu-mipsel: the
      # 16-byte target input_event layout (compile-asserted in the
      # production build via warn-clean) and the endianness/struct
      # paths of the daemon loop on the real target arch.
      checks.keymapd-mips = pkgs.runCommand "keymapd-mips-check"
        {
          nativeBuildInputs = [ pkgs.zig pkgs.qemu ];
        }
        ''
          export ZIG_GLOBAL_CACHE_DIR=$(mktemp -d)
          export ZIG_LOCAL_CACHE_DIR=$(mktemp -d)
          W=$PWD/work
          mkdir -p $W
          zig cc -target mipsel-linux-musleabihf -mcpu=mips32r2 -Os -static \
            -DKEYMAPD_TEST \
            -I ${../dps-l2/mod/keymapd} \
            -DKM_SD='"'$W/sdkeymap.txt'"' \
            -DKM_INT='"'$W/intkeymap.txt'"' \
            -DKD_LOG='"'$W/keymapd.log'"' \
            -DKD_MARKER='"'$W/keymapd.on'"' \
            ${../dps-l2/mod/keymapd/keymapd.c} \
            ${../tests/keymapd_test.c} -o $W/keymapd_test_mips
          ${pkgs.qemu}/bin/qemu-mipsel $W/keymapd_test_mips $W > $out
          grep -q "ALL KEYMAPD CHECKS PASSED" $out
        '';

      # 207 Phase 6: the scale-bar generator gate
      # (tests/scale_pngs_check.py).  gen_scale_pngs.py resolved its
      # font through three dirnames -> <res>/litegui/fonts/, which does
      # not exist, and fell back SILENTLY to Pillow's bitmap default -
      # the shipped 206 iir/dpll scale bars carry those labels.  The
      # fixed generator resolves <res>/fonts/ and REFUSES to render
      # without a font; the gate proves both against a synthetic
      # fixture in the device layout (font only where the fixed path
      # looks, so the buggy path fails the gate) plus tick/label/left-
      # block pixel checks and the --font host route.  Structural, not
      # byte-golden: survives Pillow bumps while still catching the
      # silent-fallback class.  (The regenerated PNGs ship with the 207
      # pair flip.)
      checks.scale-pngs = pkgs.runCommand "scale-pngs-check"
        {
          nativeBuildInputs = [ (pkgs.python3.withPackages (ps: [ ps.pillow ])) ];
        }
        ''
          mkdir -p $PWD/work
          ${pkgs.python3.withPackages (ps: [ ps.pillow ])}/bin/python3 \
            ${../tests/scale_pngs_check.py} \
            ${../dps-l2/mod/gen_scale_pngs.py} \
            ${../dps-l2/mod/fonts/SSTRg.TTF} \
            $PWD/work > $out
          grep -q "ALL SCALE PNG CHECKS PASSED" $out
        '';

      # 207 Phase 6: the player-profile SOURCE gate (the
      # fixture half - the exact ELF size, the fingerprint sentinels,
      # and every patch-table anchor word against the real extracted
      # player - runs in the LOCAL firmware audit's H section: the
      # player binary is LFS/analysis content the flake cannot see).
      # Here: tests/player_profile_check.py --header-only proves the
      # profile is the single source (the moved constants are gone from
      # the TU and referenced by it, no raw widget-record literals, the
      # fingerprint gate sits inside the DPSMOD_UI_V2 seam, the
      # sentinel addresses sit in the player's LOAD range), and the
      # SEAM ARM ITSELF must compile on the real target with strict
      # flags - the gate is dead code in the shipped build until the
      # 207 pair flips it on, and untested code rots.
      checks.player-profile = pkgs.runCommand "player-profile-check"
        {
          nativeBuildInputs = [ pkgs.python3 pkgs.zig ];
        }
        ''
          export ZIG_GLOBAL_CACHE_DIR=$(mktemp -d)
          export ZIG_LOCAL_CACHE_DIR=$(mktemp -d)
          ${pkgs.python3}/bin/python3 ${../tests/player_profile_check.py} \
            --header-only \
            ${../dps-l2/mod/libdpsmod/libdpsmod_trace.c} \
            ${../dps-l2/mod/libdpsmod/player_profile.h} > $out
          grep -q "ALL PLAYER PROFILE CHECKS PASSED" $out
          ${pkgs.zig}/bin/zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2 -c \
            -I ${../dps-l2/mod/libdpsmod} -I ${../dps-l2/mod/keymapd} -DDPSMOD_UI_V2 \
            -Wall -Wextra -Werror -Wno-misleading-indentation \
            -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-parameter \
            -Wno-unused-function -Wno-unused-const-variable -Wno-cast-function-type-mismatch \
            ${../dps-l2/mod/libdpsmod/libdpsmod_trace.c} -o /dev/null \
            || { echo "the DPSMOD_UI_V2 seam arm does not compile on mipsel" >> $out; exit 1; }
          echo "  ok   the DPSMOD_UI_V2 seam arm compiles on mipsel (strict)" >> $out
          echo "ALL PLAYER PROFILE CHECKS PASSED (with the seam-arm compile)" >> $out
        '';

      # Manual run: the full framework-call log on stdout.
      apps.scale-harness = {
        type = "app";
        program = "${pkgs.writeShellScriptBin "scale-harness" ''
          exec ${pkgs.qemu}/bin/qemu-mipsel ${scale-harness}/bin/scale-harness
        ''}/bin/scale-harness";
      };
    };
}
