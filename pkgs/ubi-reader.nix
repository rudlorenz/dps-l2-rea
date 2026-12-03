{
  lib,
  python3Packages,
  fetchPypi,
}:

python3Packages.buildPythonApplication rec {
  pname = "ubi_reader";
  version = "0.8.16";
  pyproject = true;

  src = fetchPypi {
    inherit pname version;
    hash = "sha256-1tgbGcPd2B4h2DpaoZ+d+h9uYb852GbOpL0FgbJDvTk=";
  };

  build-system = with python3Packages; [ poetry-core ];

  # Declared by the upstream pyproject; all three are already in nixpkgs
  # at versions satisfying the constraints. lzallright is a pure-Python
  # LZO implementation, so no native liblzo is needed.
  propagatedBuildInputs = with python3Packages; [
    cryptography
    lzallright
    zstandard
  ];

  # No test suite ships in the sdist; the tool is validated against
  # real images (see dps-l2 firmware analysis).
  doCheck = false;

  meta = {
    description = "Extract files from UBI and UBIFS images";
    homepage = "https://github.com/onekey-sec/ubi_reader";
    license = lib.licenses.gpl3Only;
    mainProgram = "ubireader_extract_files";
    platforms = lib.platforms.unix;
  };
}
