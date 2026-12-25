{
  description = "Unpack a local repack into the Steam folder of a game you own";

  # Same revision as the system config, so little extra is downloaded.
  inputs.nixpkgs.url = "github:NixOS/nixpkgs/ac588ef1c914865dad517b337ea0eb9694a4021c";

  outputs = { nixpkgs, ... }:
    let
      pkgs = nixpkgs.legacyPackages.x86_64-linux;
      inherit (pkgs) lib;

      cmakeTool = name: args: pkgs.stdenv.mkDerivation ({
        inherit name;
        src = ./native + "/${name}";
        nativeBuildInputs = [ pkgs.cmake ];
        doCheck = false; # run ctest during development; see each README
      } // args);

      loader64 = cmakeTool "loader64" { };
      loader32 = cmakeTool "loader32" { hardeningDisable = [ "all" ]; };

      precompSource = pkgs.fetchzip {
        url = "https://codeload.github.com/schnaader/precomp-cpp/tar.gz/a11b077425fb6f6c22fc39c3265a2c1af7333665";
        extension = "tar.gz";
        hash = "sha256-DM6CFb00uXakZOg0OUj1cDne13FpN3UukSSTGQO5ddU=";
      };
      # xtool data is only restored byte for byte by this release
      lz4Source = pkgs.runCommand "lz4-1.8.3" { } ''
        mkdir $out && tar xf ${pkgs.fetchurl {
          url = "https://github.com/lz4/lz4/archive/refs/tags/v1.8.3.tar.gz";
          sha256 = "33af5936ac06536805f9745e0b6d61da606a1f8b4cc5c04dd3cbaca3b9b4fc43";
        }} --strip-components=1 -C $out
      '';
      codecs = cmakeTool "codecs" {
        nativeBuildInputs = [ pkgs.cmake pkgs.python3 ];
        cmakeFlags = [ "-DFETCHCONTENT_SOURCE_DIR_LZ4=${lz4Source}" ];
        # precomp's build writes into its source folder
        preConfigure = ''
          cp -r --no-preserve=mode ${precompSource} ../precomp-source
          cmakeFlagsArray+=("-DFETCHCONTENT_SOURCE_DIR_PRECOMP=$(realpath ../precomp-source)")
        '';
        postInstall = "install -m755 precomp $out/bin/precomp";
      };

      lzmaSource = pkgs.runCommand "lzma-sdk-19.00" { nativeBuildInputs = [ pkgs.libarchive ]; } ''
        mkdir $out && bsdtar -xf ${pkgs.fetchurl {
          url = "https://www.7-zip.org/a/lzma1900.7z";
          sha256 = "00f569e624b3d9ed89cf8d40136662c4c5207eaceb92a70b1044c77f84234bad";
        }} -C $out
      '';
      hdiffSource = pkgs.runCommand "hdiffpatch-2.5.3" { } ''
        mkdir $out && tar xf ${pkgs.fetchurl {
          url = "https://github.com/sisong/HDiffPatch/archive/refs/tags/v2.5.3.tar.gz";
          sha256 = "1af7c6610188f5de755b8fcfb6fa63021de31aad8fac533fc1fc0d7c957b8a42";
        }} --strip-components=1 -C $out
      '';
      rebuild = cmakeTool "rebuild" {
        nativeBuildInputs = [ pkgs.cmake pkgs.pkg-config ];
        buildInputs = [ pkgs.libogg pkgs.zlib ];
        cmakeFlags = [
          "-DBUILD_TESTING=OFF"
          "-DFETCHCONTENT_SOURCE_DIR_LZMASDK=${lzmaSource}"
          "-DFETCHCONTENT_SOURCE_DIR_HDIFFPATCH=${hdiffSource}"
        ];
      };

      fgcrc = pkgs.runCommandCC "fgcrc" { } ''
        mkdir -p $out/bin
        $CC -O2 -shared -fPIC -o $out/bin/libfgcrc.so ${./native/fgcrc/fgcrc.c}
      '';

      # `codecs` looks for precomp beside itself, so everything goes into one folder
      tools = pkgs.symlinkJoin {
        name = "repack_user-tools";
        paths = [ loader64 loader32 codecs rebuild fgcrc pkgs.xdelta pkgs.bubblewrap ];
      };

      cli = pkgs.writeShellApplication {
        name = "repack_user";
        runtimeInputs = [ pkgs.python3 ];
        text = ''
          export REPACK_USER_TOOLS=${tools}/bin PYTHONDONTWRITEBYTECODE=1
          exec python3 ${lib.fileset.toSource {
            root = ./.;
            fileset = lib.fileset.fileFilter (f: f.hasExt "py") ./.;
          }}/repack_user.py "$@"
        '';
      };

      gui = pkgs.stdenv.mkDerivation {
        pname = "repack_user-gui";
        version = "0.1";
        src = ./gui;
        nativeBuildInputs = [ pkgs.cmake pkgs.ninja pkgs.qt6.wrapQtAppsHook ];
        buildInputs = with pkgs.qt6; [ qtbase qtdeclarative qtwayland ];
        qtWrapperArgs = [ "--prefix PATH : ${lib.makeBinPath [ cli ]}" ];
      };
    in
    {
      packages.x86_64-linux = {
        inherit tools;
        gui = gui // { meta.mainProgram = "repack_user-gui"; };
        default = pkgs.symlinkJoin {
          name = "repack_user";
          paths = [ cli gui ];
        };
      };
    };
}
