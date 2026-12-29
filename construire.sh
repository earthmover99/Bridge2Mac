#!/bin/bash
# fabrique Bridge2Mac.app dans construit/. faut xcode et mingw-w64 (brew install mingw-w64)
set -euo pipefail
cd "$(dirname "$0")"
command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "Il manque mingw-w64 : brew install mingw-w64"; exit 1; }
# dabord la partie windows, apres lappli mac
make -C pont bridge2mac-host32.exe bridge2mac-host64.exe preview32.exe preview64.exe pont-natif.dylib bridge2mac-macos
swift build -c release
BIN="$(swift build -c release --show-bin-path)"
mkdir -p construit
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
APP="$STAGE/root/Bridge2Mac.app"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp -X "$BIN/PontVST" "$BIN/pontcli" "$APP/Contents/MacOS/"
cp -X Rosetta.command Installer-composants.command pont/preview32.exe pont/preview64.exe pont/bridge2mac-host32.exe pont/bridge2mac-host64.exe pont/pont-natif.dylib pont/bridge2mac-macos pont/LICENSE logo/icone.icns logo/logo-petit.png ressources/SYNSOEMU.DLL "$APP/Contents/Resources/"
bash embarquer.sh "$APP/Contents/Resources"
cat > "$APP/Contents/Info.plist" <<'P'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>Bridge2Mac</string>
<key>CFBundleIconFile</key><string>icone</string>
<key>CFBundleExecutable</key><string>PontVST</string>
<key>CFBundleIdentifier</key><string>local.pontvst.app</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>0.5.2</string>
<key>CFBundleVersion</key><string>7</string>
<key>LSMinimumSystemVersion</key><string>12.0</string>
<key>NSHighResolutionCapable</key><true/>
</dict></plist>
P
# jenleve mon nom du fichier, pas besoin que tout le monde le voie
strip -S "$APP/Contents/MacOS/PontVST" "$APP/Contents/MacOS/pontcli"
codesign --force --sign - "$APP/Contents/Resources/bridge2mac-macos"
codesign --force --sign - "$APP/Contents/Resources/pont-natif.dylib"
codesign --force --sign - "$APP/Contents/MacOS/pontcli"
codesign --force --sign - "$APP"
codesign --verify --deep --strict "$APP"
pkgbuild --analyze --root "$STAGE/root" "$STAGE/composants.plist"
/usr/bin/plutil -replace 0.BundleIsRelocatable -bool NO "$STAGE/composants.plist"
pkgbuild --root "$STAGE/root" --component-plist "$STAGE/composants.plist" \
	--install-location /Applications --identifier local.pontvst.app --version 0.5.2 \
	--scripts installation "$STAGE/Bridge2Mac.pkg"
rm -rf construit/Bridge2Mac.app
ditto "$APP" construit/Bridge2Mac.app
mv "$STAGE/Bridge2Mac.pkg" construit/Bridge2Mac.pkg
echo "Prêt dans construit/"
