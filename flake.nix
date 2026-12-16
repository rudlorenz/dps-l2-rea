{
  description = "DPS REA: reverse-engineering workbench for the Oriolus DPS-L2 firmware (REA)";

  nixConfig = {
    substituters = [
      "https://mirror.yandex.ru/nixos/"
    ];
  };

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";
    flake-parts.url = "github:hercules-ci/flake-parts";
    import-tree.url = "github:vic/import-tree";
  };

  outputs =
    inputs: inputs.flake-parts.lib.mkFlake { inherit inputs; } (inputs.import-tree [ ./modules ]);
}
