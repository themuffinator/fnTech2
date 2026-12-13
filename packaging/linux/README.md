# Linux Packaging Recipes

All fnTech2 Linux packages are strictly **engine-only** (`-Dbuild-game=false
-Dbuild-rerelease-game=false`). They never redistribute retail game data,
`.pak`/`.kpf` archives, or proprietary runtimes.

## Flatpak (Flathub & Steam Deck Discover)

Manifest: [`packaging/flatpak/io.github.themuffinator.fnTech2.yml`](../flatpak/io.github.themuffinator.fnTech2.yml)

```sh
flatpak-builder --user --install --force-clean build-flatpak \
  packaging/flatpak/io.github.themuffinator.fnTech2.yml
flatpak run io.github.themuffinator.fnTech2
```

The manifest grants read-only access to `~/.local/share/Steam`, `~/.steam`,
and Flatpak Steam libraries so Steam Deck and Linux desktop users can launch
their legitimate Steam installations immediately.

## AppImage

Script: [`packaging/linux/build-appimage.sh`](build-appimage.sh)

```sh
meson install -C meson/build/linux-dev --tags runtime --destdir /tmp/fntech2-stage
./packaging/linux/build-appimage.sh /tmp/fntech2-stage fnTech2-x86_64.AppImage
```

## Arch Linux (AUR)

Template: [`packaging/linux/PKGBUILD.in`](PKGBUILD.in) — replace `@VERSION@`
and update `sha256sums` from the release's `SHA256SUMS.txt`.

## Architecture-neutral titles & native POSIX companion modules

Architecture-neutral profiles — **Quake** (`q1`), **Quake Rerelease** (`q1re`),
**Hexen II** (`hexen2`), **Daikatana** (`daikatana`), **Anachronox**
(`anachronox`), and **Soldier of Fortune** (`sof`) — run on Linux x64 and ARM64
immediately with your read-only retail assets and require no native `.so` game
module.

For native-module titles whose retail Windows releases ship Windows DLLs,
Linux users supply a matching native 64-bit `.so` game library alongside their
legitimate retail assets:

- Classic `q2`: install your distribution's `yamagi-quake2` package (fnTech2
  automatically discovers `/usr/lib/**/yamagi-quake2/<mod>/game.so` with `0644`
  permissions), or build with `-Dbuild-game=true` and point
  `FNTECH2_GAMELIB_DIR` / `+set sys_gamelibpath` at the directory.
- Rerelease `q2re`: build the GPL `subprojects/rerelease-game` module with
  `-Dbuild-rerelease-game=true` and place `game_x86_64.so` / `game_aarch64.so`
  in your `homedir` or `FNTECH2_GAMELIB_DIR`.
- Standalone native-module titles (`tfol`, `aqtion`, `dday`, `ufoai`): supply
  the matching Linux `.so` library (`kmq2gamex64.so`, `gamex86_64.so`, or
  `game.so`) in the game directory or `FNTECH2_GAMELIB_DIR`.
