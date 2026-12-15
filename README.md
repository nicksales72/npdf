# npdf

A pdf and epub reader like no other.

## NixOS

From the repository root, build and run `npdf` without adding it to a profile:

```sh
nix-build
./result/bin/npdf document.pdf
```

To install it declaratively, add the package to `environment.systemPackages`
in `configuration.nix`. This example assumes the checkout is in `./npdf`
beside that file; adjust the path to match yours.

```nix
environment.systemPackages = [
  (pkgs.callPackage ./npdf/package.nix { })
];
```

Apply the change with your usual NixOS rebuild. The package includes the
`npdf` command and a desktop launcher.

## Build

Requires a c++20 compiler, cmake 3.24 or newer, qt 6.4 or newer, and mupdf.

Fedora:

```sh
sudo dnf install cmake gcc-c++ qt6-qtbase-devel mupdf-devel
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
sudo cmake --install build
```

Arch Linux:

```sh
sudo pacman -S cmake gcc qt6-base mupdf
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
sudo cmake --install build
```

Run without installing:

```sh
./build/npdf
./build/npdf document.pdf
./build/npdf first.pdf second.epub
```

The build directory must be writable by your user. If the source tree is in a
read-only location such as `/opt`, place the build directory elsewhere:

```sh
cmake -S /opt/npdf -B "$HOME/.cache/npdf-build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$HOME/.cache/npdf-build" --parallel
sudo cmake --install "$HOME/.cache/npdf-build"
```

## Shortcuts

| Shortcut | Action |
| --- | --- |
| `Ctrl+O` | Open one or more documents |
| `Ctrl+F` | Search the active document |
| `Enter` / `Shift+Enter` | Next / previous search result |
| `Ctrl+W` | Close the active tab |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | Switch tabs |
| `Ctrl++` / `Ctrl+-` | Zoom in / out |
| `Ctrl+0` | Actual size |
| `Ctrl+Shift+0` | Fit width |
| `F9` | Toggle the contents panel |
| `J` / `K`, arrows | Scroll |
| `Space`, `Page Up`, `Page Down` | Move by screen |
| `Home` / `End` | First / last page |
| Middle-button drag | Pan |

## Tests

```sh
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

## Screenshots

![Home Page](/assets/home.png)
![Read Page](/assets/read.png)
