{
  description = "Perennis - Open extensible embedded audio effects platform for Electrosmith Daisy Seed / Seed3";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";

    libdaisy = {
      url = "git+https://github.com/daisyaudio/libDaisy.git?submodules=1&rev=d74d16d43e4b3079725552ea9bbabc0114292ce7";
      flake = false;
    };
  };

  outputs = { self, nixpkgs, libdaisy }:
    let
      supportedSystems = [ "x86_64-linux" "aarch64-linux" "x86_64-darwin" "aarch64-darwin" ];
      forAllSystems = f: nixpkgs.lib.genAttrs supportedSystems (system: f {
        pkgs = import nixpkgs { inherit system; };
      });
    in
    {
      devShells = forAllSystems ({ pkgs }: {
        default = pkgs.mkShell {
          name = "perennis-dev";
          packages = with pkgs; [
            gcc-arm-embedded
            cmake
            ninja
            gnumake
            python3
            dfu-util
            openocd
            pkg-config
            git
            clang-tools
          ];

          LIBDAISY_DIR = "${libdaisy}";

          shellHook = ''
            export PERENNIS_ROOT="$PWD"
            echo "Perennis dev environment ready"
            echo "  ARM GCC:      $(arm-none-eabi-gcc --version | head -n1)"
            echo "  Host CXX:     $(c++ --version | head -n1)"
            echo "  CMake:        $(cmake --version | head -n1)"
            echo "  LIBDAISY_DIR: $LIBDAISY_DIR"
          '';
        };
      });

      packages = forAllSystems ({ pkgs }:
        let
          commonTools = with pkgs; [
            gcc-arm-embedded
            cmake
            ninja
            python3
          ];

          perennis-pkg = pkgs.stdenvNoCC.mkDerivation {
            pname = "perennis-pkg";
            version = "0.1.0";
            src = ./tools/perennis-pkg;
            nativeBuildInputs = [ pkgs.makeWrapper ];
            installPhase = ''
              mkdir -p $out/bin $out/libexec
              cp perennis_pkg.py $out/libexec/perennis_pkg.py
              makeWrapper ${pkgs.python3}/bin/python3 $out/bin/perennis-pkg \
                --add-flags "$out/libexec/perennis_pkg.py"
            '';
          };

          plugins-arm = pkgs.stdenvNoCC.mkDerivation {
            pname = "perennis-plugins-arm";
            version = "0.1.0";
            src = self;
            nativeBuildInputs = commonTools;
            dontUseCmakeConfigure = true;
            dontUseNinjaBuild = true;
            dontUseNinjaInstall = true;
            dontFixup = true;
            buildPhase = ''
              cmake -S plugins -B build-plugins -G Ninja \
                -DPERENNIS_BUILD_TARGET=arm \
                -DCMAKE_BUILD_TYPE=Release \
                -DPYTHON3_EXECUTABLE=${pkgs.python3}/bin/python3
              cmake --build build-plugins
            '';
            installPhase = ''
              mkdir -p $out/plugins $out/elf
              cp build-plugins/*.prx $out/plugins/
              cp build-plugins/*.elf $out/elf/
              cp build-plugins/*.map $out/elf/ || true
            '';
          };

          firmware-qspi = pkgs.stdenvNoCC.mkDerivation {
            pname = "perennis-firmware-qspi";
            version = "0.1.0";
            src = self;
            nativeBuildInputs = commonTools;
            dontUseCmakeConfigure = true;
            dontUseNinjaBuild = true;
            dontUseNinjaInstall = true;
            dontFixup = true;
            buildPhase = ''
              cmake -S firmware -B build-fw-qspi -G Ninja \
                -DLIBDAISY_DIR=${libdaisy} \
                -DCMAKE_C_COMPILER=${pkgs.gcc-arm-embedded}/bin/arm-none-eabi-gcc \
                -DPERENNIS_HOST_STORAGE=qspi \
                -DCMAKE_BUILD_TYPE=Release
              cmake --build build-fw-qspi
            '';
            installPhase = ''
              mkdir -p $out
              cp build-fw-qspi/perennis_host.* $out/
            '';
          };

          desktop-tests = pkgs.stdenv.mkDerivation {
            pname = "perennis-desktop-tests";
            version = "0.1.0";
            src = self;
            nativeBuildInputs = [ pkgs.cmake pkgs.ninja pkgs.python3 ];
            dontUseCmakeConfigure = true;
            dontUseNinjaBuild = true;
            dontUseNinjaInstall = true;
            buildPhase = ''
              cmake -S . -B build-desktop -G Ninja -DCMAKE_BUILD_TYPE=Release
              cmake --build build-desktop
            '';
            doCheck = true;
            checkPhase = ''
              ctest --test-dir build-desktop --output-on-failure
            '';
            installPhase = ''
              mkdir -p $out/bin
              cp build-desktop/tests/test_* $out/bin/
              cp build-desktop/bin/perennis-render $out/bin/
            '';
          };

          release-bundle = pkgs.runCommand "perennis-bundle" { } ''
            mkdir -p $out/firmware $out/sdcard/EFFECTS $out/elf $out/bin
            cp ${firmware-qspi}/* $out/firmware/
            cp ${plugins-arm}/plugins/*.prx $out/sdcard/EFFECTS/
            cp ${plugins-arm}/elf/* $out/elf/
            cp ${perennis-pkg}/bin/perennis-pkg $out/bin/
            cp ${desktop-tests}/bin/perennis-render $out/bin/
          '';
        in
        {
          inherit perennis-pkg plugins-arm firmware-qspi desktop-tests release-bundle;
          default = release-bundle;
        }
      );

      checks = forAllSystems ({ pkgs }: {
        desktop-tests = self.packages.${pkgs.stdenv.hostPlatform.system}.desktop-tests;
        arm-e2e = pkgs.runCommand "perennis-arm-e2e-check" {
          nativeBuildInputs = [ pkgs.gcc-arm-embedded pkgs.python3 ];
        } ''
          python3 ${self}/tests/test_elf_and_prx_e2e.py \
            --plugins-dir ${self.packages.${pkgs.stdenv.hostPlatform.system}.plugins-arm}/plugins \
            --elf-dir ${self.packages.${pkgs.stdenv.hostPlatform.system}.plugins-arm}/elf \
            --firmware-elf ${self.packages.${pkgs.stdenv.hostPlatform.system}.firmware-qspi}/perennis_host.elf \
            --pkg-tool ${self}/tools/perennis-pkg/perennis_pkg.py
          touch $out
        '';
      });
    };
}
