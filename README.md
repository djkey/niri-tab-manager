# nirimap

Fast, lightweight 2D workspace & window tab manager for **Niri**, written in C++20 on pure Wayland (`wlr-layer-shell`) with Cairo/Pango rendering and direct `$NIRI_SOCKET` IPC.

## Features (v1.3)
- **Zero subprocesses, 0% idle CPU:** single-threaded `poll()` loop over `$NIRI_SOCKET` (`EventStream`), Wayland fd, and control socket.
- **Direct Niri integration:** proportional 2D workspace map (rows = workspaces, columns = windows) with viewport reconstruction and active/anchor highlighting.
- **Drag-and-drop:** reorder windows inside a row, move across workspaces, or drop onto `+ New` while preserving viewport position.
- **Smooth display:** double-buffered SHM rendering, cached SVG/PNG background icons, ellipsized multi-line titles, vertical and horizontal (`Shift + scroll`) scrolling.
- **3 trigger methods:**
  1. Hotkey via `nirimapctl toggle`
  2. Configurable screen edge/corner trigger (`[trigger]` in `config.ini`: `none | click | hover`, 3 px bottom by default)
  3. Direct UNIX control socket (`$XDG_RUNTIME_DIR/nirimap.sock`)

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
This installs two binaries: `nirimap` and `nirimapctl`.

### Nix / NixOS
**With Flakes:**
```nix
# In flake.nix inputs:
inputs.nirimap.url = "github:djkey/niri-tab-manager/v1.4.1";

# In environment.systemPackages (or home.packages):
inputs.nirimap.packages.${pkgs.system}.default
```

**Without Flakes (`default.nix`):**
```nix
nirimap = pkgs.callPackage (pkgs.fetchFromGitHub {
  owner = "djkey";
  repo = "niri-tab-manager"; # GitHub repository slug
  rev = "v1.4.1";
  hash = pkgs.lib.fakeHash; # replace with the real hash Nix prints on first build
}) {};
```
Add `nirimap` to `environment.systemPackages`.

**Dev shell:**
```bash
nix develop
# or without flakes:
nix-shell --run "cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j\$(nproc)"
```

## Usage

Start the daemon (e.g., via systemd user service or `spawn-at-startup` in Niri):
```bash
nirimap
```

Control via CLI or socket (`$XDG_RUNTIME_DIR/nirimap.sock`):
```bash
nirimapctl toggle   # show/hide
nirimapctl open     # show
nirimapctl pin      # open pinned (clicks above pass through)
nirimapctl close    # hide
nirimapctl status   # JSON status
nirimapctl reload   # reload config.ini
nirimapctl reset    # reset config.ini to defaults and reload
nirimapctl config   # open config.ini in default editor
```

Example Niri binding (`~/.config/niri/config.kdl`):
```kdl
binds {
    Mod+Tab { spawn "nirimapctl" "toggle"; }
}
```
