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
            -I ${../dps-l2/mod/libdpsmod} \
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
          nativeBuildInputs = [ pkgs.bash pkgs.dash pkgs.coreutils pkgs.gnugrep pkgs.gnused ];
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
            -Wl,--image-base=0x12000000 -I ${../dps-l2/mod/libdpsmod} \
            -DMODDIR="\"$W/firmod_test\"" -DTESTNODE="\"$W/firmod_test/node\"" \
            ${../tests/fir_script_dump.c} -ldl -o $W/dump_test
          zig cc -target mipsel-linux-musleabihf -mcpu=mips32r2 -Os -static \
            -Wl,--image-base=0x12000000 -I ${../dps-l2/mod/libdpsmod} \
            -DMODDIR="\"$W/firmod_prod\"" \
            ${../tests/fir_script_dump.c} -ldl -o $W/dump_prod
          printf '#!/bin/sh\nexec ${pkgs.qemu}/bin/qemu-mipsel '$W'/dump_test "$@"\n' > $W/qtest
          printf '#!/bin/sh\nexec ${pkgs.qemu}/bin/qemu-mipsel '$W'/dump_prod "$@"\n' > $W/qprod
          chmod +x $W/qtest $W/qprod
          ${pkgs.python3}/bin/python3 ${../tests/fir_shell_check.py} \
            --dump-test $W/qtest --dump-prod $W/qprod --work $W \
            --dash ${pkgs.dash}/bin/dash \
            --trace ${../dps-l2/mod/libdpsmod/libdpsmod_trace.c} > $out
          grep -q "ALL FIR SHELL CHECKS PASSED" $out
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
            -I ${../dps-l2/mod/libdpsmod} \
            -Wall -Wextra -Werror -Wno-misleading-indentation \
            -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-parameter \
            -Wno-unused-function -Wno-unused-const-variable -Wno-cast-function-type-mismatch \
            ${../dps-l2/mod/libdpsmod/libdpsmod_trace.c} -o /dev/null \
            || { echo "libdpsmod_trace.c: warnings on the real target" >> $out; exit 1; }
          echo "  ok   libdpsmod_trace.c (mipsel -Wall -Wextra -Werror, final-noise -Wno'd)" >> $out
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
            ${../dps-l2/mod/overlay/etc/init.d/S95_dpsmark} > $out \
            || { echo "shellcheck findings in the overlay scripts" >> $out; exit 1; }
          echo "ALL SHELLCHECK CHECKS PASSED" >> $out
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
