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
    in
    {
      # The MIPS harness binary (static, musl): also usable by hand,
      #   nix run .#scale-harness   (runs it under qemu, see below)
      packages.scale-harness = scale-harness;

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

      # scrobbled 1.4 (build 206) semantic gate: the Part B rework run
      # on the host against a real SQLite DB + a fake interrupt file -
      # the inotify event path, the fixed 30 s rule, no-S-line
      # abandonment, pause accounting, the polling fallback, and the
      # greps for the removed 1.3 clock machinery (scrobbler_spec §3.7).
      # ~45 s (the fallback scenario waits out the idle 30 s DB poll).
      checks.scrobbler-host = pkgs.runCommand "scrobbler-host-check"
        {
          nativeBuildInputs = [ pkgs.gcc pkgs.python3 ];
        }
        ''
          # the whole scrobbler dir (the script cds to its own directory
          # and compiles the sources next to it)
          bash ${../dps-l2/mod/scrobbler}/host_test.sh > $out
          grep -q "ALL SCROBBLER HOST CHECKS PASSED" $out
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
