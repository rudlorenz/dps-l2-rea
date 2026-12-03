{
  lib,
  stdenv,
  fetchurl,
}:

stdenv.mkDerivation (finalAttrs: {
  pname = "rea-agents";
  version = "7.0.0";

  src = fetchurl {
    url = "https://registry.npmjs.org/rea-agents/-/rea-agents-${finalAttrs.version}.tgz";
    hash = "sha256-pBYmHbMRbFwrjGaWVi0SR3r9dtwP8z+3WlpGKENV1eo=";
  };

  # The published tarball bundles the complete runtime dependency tree
  # (bundleDependencies, including prebuilt platform natives such as
  # @napi-rs/lzma and @lydell/node-pty) and the prebuilt dist/. There is
  # nothing to configure or build; npm is not involved at all.
  #
  # One dependency is intentionally absent: `frida` (live
  # instrumentation). It is not part of the bundled node_modules — its
  # npm install script fetches a prebuilt binding from the network — so
  # the frida tool family is unavailable in this package; REA runs
  # without it and reports that family as missing.
  dontConfigure = true;
  dontBuild = true;

  installPhase = ''
    runHook preInstall

    # unpackPhase chdirs into the tarball's "package" source root; copy
    # its contents (including dotfile plugin manifests) into place.
    install -d $out/lib/node_modules
    cp -r . $out/lib/node_modules/rea-agents

    # bin entries from the package manifest: rea, rea-agents
    install -d $out/bin
    ln -s $out/lib/node_modules/rea-agents/scripts/rea.mjs $out/bin/rea
    ln -s $out/lib/node_modules/rea-agents/scripts/rea.mjs $out/bin/rea-agents

    runHook postInstall
  '';

  meta = {
    description = "Reverse engineer anything from your terminal or agent with one CLI and MCP server";
    homepage = "https://github.com/morluto/rea";
    license = lib.licenses.mit;
    mainProgram = "rea";
    platforms = lib.platforms.unix;
  };
})
