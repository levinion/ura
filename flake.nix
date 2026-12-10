{
  description = "Ura Wayland compositor development shell";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f system);
    in {
      devShells = forAllSystems (system:
        let
          pkgs = import nixpkgs { inherit system; };
          llvm = pkgs.llvmPackages_21;
        in {
          default = pkgs.mkShell {
            packages = with pkgs; [
              llvm.clang
              llvm.lld
              cmake
              ninja
              pkg-config
              git
              sccache
              shader-slang

              wlroots_0_20
              wayland
              wayland-protocols
              wayland-scanner
              libxkbcommon
              libinput
              libdrm
              mesa
              pixman
              gdk-pixbuf
              libnotify
              vulkan-headers
              vulkan-loader
              glaze
            ];

            shellHook = ''
              export CC=${llvm.clang}/bin/clang
              export CXX=${llvm.clang}/bin/clang++
              export CMAKE_C_COMPILER="$CC"
              export CMAKE_CXX_COMPILER="$CXX"
              export CMAKE_EXPORT_COMPILE_COMMANDS=ON
              echo "Ura dev shell (clang 21). Run: cmake -B build -G Ninja && cmake --build build"
            '';
          };
        });
    };
}
