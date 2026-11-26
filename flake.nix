{
  description = "Firmware for the CHOMPI (Daisy Seed, STM32H750)";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";
    # libDaisy and DaisySP as the CHOMPI carries them: with the CHOMPI's own
    # patches (the PWM timer channel and the MIDI helpers — stock
    # electro-smith libDaisy has neither), and with the prebuilt archives the
    # firmware Makefiles ask for ("rebuilding them with a different compiler
    # is what breaks the SD card, so use these"). This rev is meter-fw, the
    # circles-1.0 release.
    chompi-src = {
      url = "github:ugrossek/CHOMPI/8478c9c93081eae87ea9416d187e8044fa5f51bd";
      flake = false;
    };
  };

  outputs = { self, nixpkgs, chompi-src }:
    let
      systems = [ "aarch64-darwin" "x86_64-darwin" "x86_64-linux" "aarch64-linux" ];
      each = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in
    {
      packages = each (pkgs:
        let
          # A vendored library subtree (with its prebuilt archive), laid out
          # as the firmware's Makefiles expect:
          #   $CHOMPI_LIBS/libDaisy/{core,build/libdaisy.a,...}
          #   $CHOMPI_LIBS/DaisySP/{Source,build/libdaisysp.a,...}
          vendored = { pname, subdir }: pkgs.stdenvNoCC.mkDerivation {
            inherit pname;
            version = "circles-1.0";
            src = chompi-src;
            dontBuild = true; # the prebuilt archive ships in the tree
            installPhase = ''
              runHook preInstall
              mkdir -p $out
              (cd firmware/chompi-tape/code/libs/${subdir} && cp -r . $out)
              runHook postInstall
            '';
          };
          libdaisy = vendored { pname = "libdaisy"; subdir = "libDaisy"; };
          daisysp = vendored { pname = "daisysp"; subdir = "DaisySP"; };
        in
        {
          inherit libdaisy daisysp;
          chompi-libs = pkgs.runCommand "chompi-libs" { } ''
            mkdir -p $out
            ln -s ${libdaisy} $out/libDaisy
            ln -s ${daisysp} $out/DaisySP
          '';
        });

      devShells = each (pkgs: {
        default = pkgs.mkShell {
          packages = [ pkgs.gcc-arm-embedded-13 pkgs.gnumake ];
          shellHook = ''
            export CHOMPI_LIBS=${self.packages.${pkgs.stdenv.hostPlatform.system}.chompi-libs}
            echo "Nix dev shell: arm-none-eabi-gcc $(arm-none-eabi-gcc -dumpversion)"
            echo "CHOMPI_LIBS=$CHOMPI_LIBS"
            echo "Build the firmware with: make -C firmware/chompi-tempo/code/src"
          '';
        };
      });
    };
}
