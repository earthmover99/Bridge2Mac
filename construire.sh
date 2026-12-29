#!/bin/bash
# Construit « Bridge2Mac.app » dans construit/. Il faut Xcode et mingw-w64 (brew install mingw-w64).
set -euo pipefail
cd "$(dirname "$0")"
command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "Il manque mingw-w64 : brew install mingw-w64"; exit 1; }
# dabord la partie windows, apres lappli mac
make -C pont vst2bridge-host32.exe vst2bridge-host64.exe preview32.exe preview64.exe pont-natif.dylib vst2bridge-macos
swift build -c release
BIN="$(swift build -c release --show-bin-path)"
APP="construit/Bridge2Mac.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$BIN/PontVST" "$BIN/pontcli" "$APP/Contents/MacOS/"
cp pont/preview32.exe pont/preview64.exe pont/vst2bridge-host32.exe pont/vst2bridge-host64.exe pont/pont-natif.dylib pont/vst2bridge-macos pont/LICENSE logo/icone.icns logo/logo-petit.png "$APP/Contents/Resources/"
cat > "$APP/Contents/Info.plist" <<'P'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>Bridge2Mac</string>
<key>CFBundleIconFile</key><string>icone</string>
<key>CFBundleExecutable</key><string>PontVST</string>
<key>CFBundleIdentifier</key><string>local.pontvst.app</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>0.2</string>
<key>CFBundleVersion</key><string>2</string>
<key>LSMinimumSystemVersion</key><string>12.0</string>
<key>NSHighResolutionCapable</key><true/>
</dict></plist>
P
# jenleve mon nom du fichier, pas besoin que tout le monde le voie
strip -S "$APP/Contents/MacOS/PontVST" "$APP/Contents/MacOS/pontcli"   # sans cela, le binaire contient le chemin du dossier personnel
codesign --force --sign - "$APP/Contents/Resources/vst2bridge-macos"
codesign --force --sign - "$APP/Contents/Resources/pont-natif.dylib"
codesign --force --sign - "$APP/Contents/MacOS/pontcli"
codesign --force --sign - "$APP"
echo "Prêt : $APP"
