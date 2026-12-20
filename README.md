# niri-tab-manager

Fast, lightweight 2D workspace & window tab manager for **Niri**, written in C++20 on pure Wayland (`wlr-layer-shell`) with Cairo/Pango rendering and direct `$NIRI_SOCKET` IPC.

## Features (v1.0)
- **Zero subprocesses, 0% idle CPU:** single-threaded `poll()` loop over `$NIRI_SOCKET` (`EventStream`), Wayland fd, and control socket.
- **Direct Niri integration:** proportional 2D workspace map (rows = workspaces, columns = windows) with viewport reconstruction and active/anchor highlighting.
- **Drag-and-drop:** reorder windows inside a row, move across workspaces, or drop onto `+ New` while preserving viewport position.
- **Smooth display:** double-buffered SHM rendering, cached SVG/PNG background icons, ellipsized multi-line titles, vertical and horizontal (`Shift + scroll`) scrolling.
- **3 trigger methods:**
  1. Hotkey via `niri-tab-manager-ctl toggle`
  2. Clickable 3 px bottom screen trigger
  3. Direct UNIX control socket (`$XDG_RUNTIME_DIR/niri-tab-manager.sock`)

## Build

### 1. Install dependencies
**Arch Linux:**
```bash
sudo pacman -S cmake pkgconf gcc wayland wayland-protocols wlroots libxkbcommon cairo pango gdk-pixbuf2 librsvg nlohmann-json
```
*(or `wlr-protocols-git` from AUR if needed for `wlr-layer-shell-unstable-v1.xml`)*

**Fedora:**
```bash
sudo dnf install cmake pkgconf-pkg-config gcc-c++ wayland-devel wayland-protocols-devel wlr-protocols-devel libxkbcommon-devel cairo-devel pango-devel gdk-pixbuf2-devel librsvg2-devel json-devel
```

**Debian / Ubuntu:**
```bash
sudo apt install cmake pkg-config g++ libwayland-dev wayland-protocols libxkbcommon-dev libcairo2-dev libpango1.0-dev libgdk-pixbuf-2.0-dev librsvg2-dev nlohmann-json3-dev
```
*(plus `wlr-protocols` providing `wlr-layer-shell-unstable-v1.xml`, e.g. via `WLR_PROTOCOLS_DIR`)*

### 2. Build and install with CMake
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
sudo cmake --install build --prefix /usr/local
```
This installs two binaries: `niri-tab-manager` and `niri-tab-manager-ctl`.

### Nix / NixOS
**With Flakes:**
```nix
# In flake.nix inputs:
inputs.niri-tab-manager.url = "github:djkey/niri-tab-manager/v1.0.0";

# In environment.systemPackages (or home.packages):
inputs.niri-tab-manager.packages.${pkgs.system}.default
```

**Without Flakes (`default.nix`):**
```nix
niriTabManager = pkgs.callPackage (pkgs.fetchFromGitHub {
  owner = "djkey";
  repo = "niri-tab-manager";
  rev = "v1.0.0";
  hash = pkgs.lib.fakeHash; # replace with the real hash Nix prints on first build
}) {};
```
Add `niriTabManager` to `environment.systemPackages`.

**Dev shell:**
```bash
nix develop
# or without flakes:
nix-shell --run "cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j\$(nproc)"
```

## Usage

Start the daemon (e.g., via systemd user service or `spawn-at-startup` in Niri):
```bash
niri-tab-manager
```

Control via CLI or socket (`$XDG_RUNTIME_DIR/niri-tab-manager.sock`):
```bash
niri-tab-manager-ctl toggle   # show/hide
niri-tab-manager-ctl open     # show
niri-tab-manager-ctl close    # hide
niri-tab-manager-ctl status   # JSON status
niri-tab-manager-ctl reload   # reload config
```

Example Niri binding (`~/.config/niri/config.kdl`):
```kdl
binds {
    Mod+Tab { spawn "niri-tab-manager-ctl" "toggle"; }
}
```
