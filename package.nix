{
  lib,
  stdenv,
  cmake,
  mupdf,
  qt6,
}:
stdenv.mkDerivation {
  pname = "npdf";
  version = "0.1.0";

  src = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./CMakeLists.txt
      ./src
      ./tests
      ./assets
      ./packaging
      ./README.md
      ./LICENSE
    ];
  };

  nativeBuildInputs = [
    cmake
    qt6.wrapQtAppsHook
  ];
  buildInputs = [
    mupdf
    qt6.qtbase
  ];

  doCheck = true;

  meta = {
    description = "Qt reader for PDF and EPUB documents";
    homepage = "https://github.com/nicksales72/npdf";
    license = lib.licenses.agpl3Plus;
    mainProgram = "npdf";
    platforms = lib.platforms.linux;
  };
}
