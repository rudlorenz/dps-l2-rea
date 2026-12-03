{ ... }:
{
  perSystem =
    { pkgs, ... }:
    {
      # REA CLI + MCP server, nix-pinned straight from the published npm
      # tarball (it bundles its runtime node_modules and prebuilt dist/).
      # Consumed by the devshells; also buildable standalone:
      #   nix build .#rea-agents
      packages.rea-agents = pkgs.callPackage ../pkgs/rea-agents.nix { };

      # UBI/UBIFS extraction for the DPS-L2 rootfs (SYSTEM.UBI is a raw
      # UBIFS image). nixpkgs has the three dependencies but not the tool
      # itself. Consumed by the devshells; also buildable standalone:
      #   nix build .#ubi-reader
      packages.ubi-reader = pkgs.callPackage ../pkgs/ubi-reader.nix { };
    };
}
