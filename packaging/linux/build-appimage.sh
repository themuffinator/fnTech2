#!/usr/bin/env bash
set -euo pipefail

# Build an engine-only fnTech2 AppImage from a Meson install staging directory.
# Usage: ./packaging/linux/build-appimage.sh <install-root> <output-appimage> [--appdir-only <dir>]

if [[ $# -lt 2 ]]; then
  echo "Usage: $0 <install-root> <output-appimage> [--appdir-only <dir>]" >&2
  exit 1
fi

INSTALL_ROOT="$1"
OUTPUT_APPIMAGE="$2"
APPDIR_ONLY=""
if [[ "${3:-}" == "--appdir-only" && -n "${4:-}" ]]; then
  APPDIR_ONLY="$4"
fi
REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
if [[ -n "$APPDIR_ONLY" ]]; then
  rm -rf "$APPDIR_ONLY"
  mkdir -p "$APPDIR_ONLY"
  APPDIR="$APPDIR_ONLY"
else
  APPDIR="$(mktemp -d "${TMPDIR:-/tmp}/fntech2-appdir.XXXXXX")"
  trap 'rm -rf "$APPDIR"' EXIT
fi

mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/share/applications" "$APPDIR/usr/share/metainfo" "$APPDIR/usr/share/doc/fntech2"
for bin in fntech2 fntech2.ded fntech2-launcher fntech2-audiozonesc; do
  if [[ -f "$INSTALL_ROOT/$bin" ]]; then
    cp -a "$INSTALL_ROOT/$bin" "$APPDIR/usr/bin/$bin"
  elif [[ -f "$INSTALL_ROOT/usr/bin/$bin" ]]; then
    cp -a "$INSTALL_ROOT/usr/bin/$bin" "$APPDIR/usr/bin/$bin"
  elif [[ -f "$INSTALL_ROOT/usr/local/bin/$bin" ]]; then
    cp -a "$INSTALL_ROOT/usr/local/bin/$bin" "$APPDIR/usr/bin/$bin"
  fi
done

python3 "$REPO_ROOT/scripts/build_sidecar_pkg.py" --output "$APPDIR/usr/bin/fntech2-pkg.fnz"
python3 "$REPO_ROOT/scripts/player_manual.py" --output "$APPDIR/usr/share/doc/fntech2/manual"
cp "$REPO_ROOT/.install/README.html" "$APPDIR/usr/share/doc/fntech2/README.html"
cp "$REPO_ROOT/LICENSE" "$APPDIR/usr/share/doc/fntech2/LICENSE"
cp "$REPO_ROOT/CREDITS.md" "$APPDIR/usr/share/doc/fntech2/CREDITS.md"
cp "$REPO_ROOT/THIRD_PARTY_NOTICES.md" "$APPDIR/usr/share/doc/fntech2/THIRD_PARTY_NOTICES.md"
cp "$REPO_ROOT/docs/MIGRATION.md" "$APPDIR/usr/share/doc/fntech2/MIGRATION.md"

cp "$REPO_ROOT/packaging/flatpak/io.github.themuffinator.fnTech2.desktop" "$APPDIR/io.github.themuffinator.fnTech2.desktop"
cp "$REPO_ROOT/packaging/flatpak/io.github.themuffinator.fnTech2.desktop" "$APPDIR/usr/share/applications/"
mkdir -p "$APPDIR/usr/share/icons/hicolor/256x256/apps"
cp "$REPO_ROOT/packaging/flatpak/io.github.themuffinator.fnTech2.png" "$APPDIR/io.github.themuffinator.fnTech2.png"
cp "$REPO_ROOT/packaging/flatpak/io.github.themuffinator.fnTech2.png" "$APPDIR/.DirIcon"
cp "$REPO_ROOT/packaging/flatpak/io.github.themuffinator.fnTech2.png" "$APPDIR/usr/share/icons/hicolor/256x256/apps/io.github.themuffinator.fnTech2.png"
cp "$REPO_ROOT/packaging/flatpak/io.github.themuffinator.fnTech2.metainfo.xml" "$APPDIR/usr/share/metainfo/"

cat > "$APPDIR/AppRun" <<'EOF'
#!/usr/bin/env bash
HERE="$(dirname "$(readlink -f "${0}")")"
export PATH="${HERE}/usr/bin:${PATH}"
if [[ "${1:-}" == "--engine" ]]; then
  shift
  exec "${HERE}/usr/bin/fntech2" "$@"
elif [[ "${1:-}" == "--dedicated" ]]; then
  shift
  exec "${HERE}/usr/bin/fntech2.ded" "$@"
else
  exec "${HERE}/usr/bin/fntech2-launcher" "$@"
fi
EOF
chmod +x "$APPDIR/AppRun"

python3 "$REPO_ROOT/scripts/package_release.py" audit "$APPDIR"

if [[ -n "$APPDIR_ONLY" ]]; then
  echo "OK AppDir staged and audited: $APPDIR"
  exit 0
fi

if ! command -v appimagetool >/dev/null 2>&1; then
  echo "appimagetool not found; AppDir prepared and audited at $APPDIR" >&2
  exit 1
fi

appimagetool "$APPDIR" "$OUTPUT_APPIMAGE"
