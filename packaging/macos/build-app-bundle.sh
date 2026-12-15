#!/usr/bin/env bash
set -euo pipefail

# Build an engine-only macOS fnTech2.app bundle from a Meson install staging directory.
# Usage: ./packaging/macos/build-app-bundle.sh <install-root> <output-app-dir> <version>

if [[ $# -lt 3 ]]; then
  echo "Usage: $0 <install-root> <output-app-dir> <version>" >&2
  exit 1
fi

INSTALL_ROOT="$1"
APP_BUNDLE="$2"
VERSION="$3"
REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"

rm -rf "$APP_BUNDLE"
mkdir -p "$APP_BUNDLE/Contents/MacOS" "$APP_BUNDLE/Contents/Frameworks" "$APP_BUNDLE/Contents/Resources"

for bin in fntech2-launcher fntech2 fntech2.ded; do
  if [[ -f "$INSTALL_ROOT/$bin" ]]; then
    cp "$INSTALL_ROOT/$bin" "$APP_BUNDLE/Contents/MacOS/$bin"
  elif [[ -f "$INSTALL_ROOT/usr/local/bin/$bin" ]]; then
    cp "$INSTALL_ROOT/usr/local/bin/$bin" "$APP_BUNDLE/Contents/MacOS/$bin"
  elif [[ -f "$INSTALL_ROOT/bin/$bin" ]]; then
    cp "$INSTALL_ROOT/bin/$bin" "$APP_BUNDLE/Contents/MacOS/$bin"
  fi
done

cp "$REPO_ROOT/LICENSE" "$APP_BUNDLE/Contents/Resources/LICENSE"
cp "$REPO_ROOT/CREDITS.md" "$APP_BUNDLE/Contents/Resources/CREDITS.md"
cp "$REPO_ROOT/THIRD_PARTY_NOTICES.md" "$APP_BUNDLE/Contents/Resources/THIRD_PARTY_NOTICES.md"
cp "$REPO_ROOT/docs/MIGRATION.md" "$APP_BUNDLE/Contents/Resources/MIGRATION.md"
if [[ -f "$REPO_ROOT/.install/README.html" ]]; then
  cp "$REPO_ROOT/.install/README.html" "$APP_BUNDLE/Contents/Resources/README.html"
fi
python3 "$REPO_ROOT/scripts/build_sidecar_pkg.py" --output "$APP_BUNDLE/Contents/MacOS/fntech2-pkg.fnz"
python3 "$REPO_ROOT/scripts/player_manual.py" --output "$APP_BUNDLE/Contents/Resources/manual"

cat > "$APP_BUNDLE/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key>
  <string>en</string>
  <key>CFBundleExecutable</key>
  <string>fntech2-launcher</string>
  <key>CFBundleIdentifier</key>
  <string>io.github.themuffinator.fnTech2</string>
  <key>CFBundleInfoDictionaryVersion</key>
  <string>6.0</string>
  <key>CFBundleName</key>
  <string>fnTech2</string>
  <key>CFBundlePackageType</key>
  <string>APPL</string>
  <key>CFBundleShortVersionString</key>
  <string>${VERSION}</string>
  <key>CFBundleVersion</key>
  <string>${VERSION}</string>
  <key>NSHighResolutionCapable</key>
  <true/>
</dict>
</plist>
EOF

python3 "$REPO_ROOT/scripts/package_release.py" audit "$APP_BUNDLE"
echo "OK macOS app bundle: $APP_BUNDLE"
