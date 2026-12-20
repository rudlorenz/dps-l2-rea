{ ... }:
{
  perSystem =
    { pkgs, config, ... }:
    let
      # unblob runs its suite (incl. e2e) in the installCheck phase; one test
      # (test_extractall_ignores_gnu_timestamp_prefix) fails in the build
      # sandbox — deselect it, keep the other ~1040 running.
      unblob' = pkgs.unblob.overrideAttrs (old: {
        disabledTests = (old.disabledTests or [ ]) ++ [
          "test_extractall_ignores_gnu_timestamp_prefix"
        ];
      });

      # Python with pwntools importable standalone (also selected for REA
      # through REA_PWNTOOLS_PYTHON below).
      pwntoolsPython = pkgs.python3.withPackages (ps: [ ps.pwntools ]);

      reaShellHook = ''
        export REA_BINWALK_COMMAND="${pkgs.binwalk}/bin/binwalk"
        export REA_UNBLOB_COMMAND="${unblob'}/bin/unblob"
        export REA_OBJDUMP_COMMAND="${pkgs.binutils}/bin/objdump"
        export REA_RIZIN_COMMAND="${pkgs.rizin}/bin/rizin"
        export REA_YARA_COMMAND="${pkgs.yara}/bin/yara"
        export REA_PWNTOOLS_PYTHON="${pwntoolsPython}/bin/python3"
        # REA's binwalk/unblob providers sandbox their child processes
        # with util-linux prlimit (default: /usr/bin/prlimit, absent on
        # NixOS). procps ps is resolved from PATH and present on the
        # host, so only prlimit needs an explicit pointer.
        export REA_FIRMWARE_PRLIMIT_COMMAND="${pkgs.util-linux}/bin/prlimit"
      '';

      # Scope: native-binary and firmware analysis for the Oriolus DPS-L2
      # `.upt` firmware task, plus the REA (rea-agents) runtime. REA requires
      # Node.js ^22.23.4 || ^24.22.1 || >=26.12.1 plus npm/npx.
      basePackages = [
        # REA runtime: node, npm, npx
        pkgs.nodejs_26

        # REA runtime: the pinned CLI/MCP server (see pkgs/rea-agents.nix)
        config.packages.rea-agents

        # Firmware: external extractors REA shells out to on Linux
        pkgs.binwalk
        unblob'

        # Firmware: UBI/UBIFS rootfs extraction (see pkgs/ubi-reader.nix)
        config.packages.ubi-reader

        # Native binaries: offline providers REA invokes
        pkgs.binutils # objdump
        pkgs.rizin
        pkgs.yara

        # Fast content search over the report/specs/sources (grep is
        # painfully slow on this tree)
        pkgs.ripgrep

        pwntoolsPython

        # Nix
        pkgs.nil
        pkgs.nixfmt

        pkgs.git-lfs

        pkgs.android-tools
      ];

      # Deep native decompilation hook (devShells.ghidra): REA's Ghidra
      # lane needs the upstream-shaped install dir (nixpkgs keeps it at
      # <ghidra>/lib/ghidra) and the JDK that this Ghidra requires
      # (12.2 wants Java >= 25). Re-running
      # 'rea setup --client opencode --yes' from inside that shell
      # records both paths in the MCP registration.
      ghidraShellHook = ''
        ${reaShellHook}
        export GHIDRA_INSTALL_DIR="${pkgs.ghidra}/lib/ghidra"
        export JAVA_HOME="${pkgs.openjdk25.home}"
      '';
    in
    {
      devShells.default = pkgs.mkShell {
        packages = basePackages;

        # Explicit selections for REA's caller-supplied providers. A setup
        # run inside this shell records these absolute paths in the MCP
        # registration, so the server finds the tools even when launched by
        # the agent outside the devshell environment.
        shellHook = reaShellHook;
      };

      # Deep native decompilation for the .upt task: enter with
      # `nix develop .#ghidra` when pseudocode output is needed.
      devShells.ghidra = pkgs.mkShell {
        packages = basePackages ++ [ pkgs.ghidra ];
        shellHook = ghidraShellHook;
      };

      # Firmware build environment (dps-l2/mod): builds the dpsmod
      # binaries and the full update image.
      #   zig cc -target mipsel-linux-gnueabihf.2.16 -mcpu=mips32r2
      #     -> libdpsmod.so + scrobbled (MIPS32r2 LE, glibc 2.16)
      #   mkfs.ubifs (mtdutils)
      #     -> SYSTEM.UBI (build_ubifs.sh: raw UBIFS, stock superblock flags)
      #   python3 + fontTools + Pillow -> the theme/font scripts
      #   patch_kernel_v13.py / repack_upt.py -> stdlib python only
      # (the base shell's python already covers the kernel patchers,
      #  repack and the audit tools: stdlib only)
      devShells.fwbuild = pkgs.mkShell {
        packages = basePackages ++ [
          pkgs.zig
          pkgs.mtdutils
          (pkgs.python3.withPackages (ps: [
            ps.fonttools
            ps.pillow
          ]))
        ];
      };
    };
}
