{ pkgs ? import <nixpkgs> {} }:

pkgs.mkShell {
  name = "niri-tab-manager-dev";

  nativeBuildInputs = with pkgs; [
    cmake
    pkg-config
    gcc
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

  shellHook = ''
    export WAYLAND_PROTOCOLS_DIR="${pkgs.wayland-protocols}/share/wayland-protocols"
    export WLR_PROTOCOLS_DIR="${pkgs.wlr-protocols}/share/wlr-protocols"
    echo "=== Niri Tab Manager (C++ / Pure Wayland) ==="
    echo "Сборка: cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j\$(nproc)"
  '';
}
