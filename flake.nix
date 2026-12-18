{
  description = "Kollage, the Qt Quick image annotation library used by Spectacular";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { self, nixpkgs }:
    let
      system = "x86_64-linux";
      pkgs = nixpkgs.legacyPackages.${system};
      kde = pkgs.kdePackages;
    in
    {
      packages.${system}.default = pkgs.stdenv.mkDerivation {
        pname = "kollage";
        version = "0.6.2-${self.shortRev or self.dirtyShortRev or "unknown"}";
        # `path:` inputs copy the whole working tree; leave out local build, package and
        # Nix outputs so a stale build/CMakeCache.txt cannot break the configure step.
        src = pkgs.lib.cleanSourceWith {
          src = pkgs.lib.cleanSource self;
          filter =
            path: _type:
            let
              top = builtins.head (pkgs.lib.splitString "/" (pkgs.lib.removePrefix "${toString self}/" (toString path)));
            in
            !(pkgs.lib.hasPrefix "build" top || pkgs.lib.hasPrefix "result" top || top == "dist" || top == "pkg");
        };

        nativeBuildInputs = [
          pkgs.cmake
          pkgs.ninja
          kde.extra-cmake-modules
        ];
        buildInputs = [
          kde.qtbase
          kde.kconfig
          pkgs.libhwy
        ];
        # Consumers link against Qt Quick and load the installed org.kollage module,
        # which imports org.kde.kirigami at runtime.
        propagatedBuildInputs = [
          kde.qtdeclarative
          kde.kirigami
        ];

        # A library: applications that use it do their own Qt wrapping.
        dontWrapQtApps = true;

        meta = {
          description = "Qt Quick image annotation library (Spectacular's fork of KQuickImageEditor)";
          homepage = "https://github.com/PsychedelicShayna/kollage";
          license = pkgs.lib.licenses.lgpl21Plus;
          platforms = [ system ];
        };
      };
    };
}
