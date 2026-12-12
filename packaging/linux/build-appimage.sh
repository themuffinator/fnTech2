#!/usr/bin/env bash
set -euo pipefail

# Build an engine-only fnTech2 AppImage from a Meson install staging directory.
# Usage: ./packaging/linux/build-appimage.sh <install-root> <output-appimage>

if [[ $# -lt 2 ]]; then
  echo "Usage: $0 <install-root> <output-appimage>" >&2
  exit 1
fi

INSTALL_ROOT="$1"
OUTPUT_APPIMAGE="$2"
REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
APPDIR="$(mktemp -d "${TMPDIR:-/tmp}/fntech2-appdir.XXXXXX")"
trap 'rm -rf "$APPDIR"' EXIT

mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/share/applications" "$APPDIR/usr/share/metainfo"
cp -a "$INSTALL_ROOT"/* "$APPDIR/usr/bin/" 2>/dev/null || true
if [[ -d "$INSTALL_ROOT/usr/bin" ]]; then
  cp -a "$INSTALL_ROOT/usr/bin/"* "$APPDIR/usr/bin/"
fi

cp "$REPO_ROOT/packaging/flatpak/io.github.themuffinator.fnTech2.desktop" "$APPDIR/io.github.themuffinator.fnTech2.desktop"
cp "$REPO_ROOT/packaging/flatpak/io.github.themuffinator.fnTech2.desktop" "$APPDIR/usr/share/applications/"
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

if ! command -v appimagetool >/dev/null 2>&1; then
  echo "appimagetool not found; AppDir prepared and audited at $APPDIR" >&2
  exit 1
fi

appimagetool "$APPDIR" "$OUTPUT_APPIMAGE"
