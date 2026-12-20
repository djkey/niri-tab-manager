{ pkgs ? import <nixpkgs> {} }:

pkgs.stdenv.mkDerivation {
  pname = "niri-tab-manager";
  version = "1.0.0";

  src = pkgs.lib.cleanSourceWith {
    src = ./.;
    filter = path: type:
      let base = baseNameOf (toString path);
      in base != "build" && base != ".cache" && base != ".direnv";
  };

  nativeBuildInputs = with pkgs; [
    cmake
    pkg-config
    wayland-scanner
    wayland-protocols
    wlr-protocols
  ];

  buildInputs = with pkgs; [
    wayland
    libxkbcommon
    cairo
    pango
    glib
    gdk-pixbuf
    librsvg
    nlohmann_json
  ];

  cmakeFlags = [
    "-DCMAKE_BUILD_TYPE=Release"
    "-DWAYLAND_PROTOCOLS_DIR=${pkgs.wayland-protocols}/share/wayland-protocols"
    "-DWLR_PROTOCOLS_DIR=${pkgs.wlr-protocols}/share/wlr-protocols"
  ];

  meta = with pkgs.lib; {
    description = "Fast 2D workspace & window tab manager for Niri (C++ / Pure Wayland)";
    platforms = platforms.linux;
  };
}
