#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
pkgutil --expand-full construit/Bridge2Mac.pkg "$T/pkg"
app="$T/pkg/Payload/Bridge2Mac.app/Contents"
codesign --verify --deep --strict "$app/.."
test -x "$T/pkg/Scripts/postinstall"
export PONT_DOSSIER="$T/pont" PONT_CLAP="$T/clap" PONT_RESSOURCES="$app/Resources"
cli="$app/MacOS/pontcli"
mkdir -p "$T/data/32" "$T/data/64"
clang -O2 -Wall -o "$T/hote" essais/hote.c
i686-w64-mingw32-gcc -O2 -shared -o "$T/data/32/Synth.dll" pont/test/fakevst.c -static-libgcc
x86_64-w64-mingw32-gcc -O2 -shared -o "$T/data/64/Synth.dll" pont/test/fakevst.c -static-libgcc
(cd "$T" && zip -qr data.zip data)
cat "$app/Resources/preview64.exe" "$T/data.zip" > "$T/Setup test.exe"
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
for outil in innoextract cabextract 7zz winetricks; do test -x "$PONT_RESSOURCES/outils/$outil"; done
if otool -L "$PONT_RESSOURCES"/outils/* 2>/dev/null | grep -E '^[[:space:]]+/(opt/homebrew|usr/local)/'; then exit 1; fi
export https_proxy=http://127.0.0.1:1 http_proxy=http://127.0.0.1:1
echo "Préparation pendant l’installation"
time "$cli" initialiser
echo "Vérification au lancement"
time "$cli" initialiser
"$cli" extraire "$T/Setup test.exe"
"$cli" ponts
for b in 64 32; do
	codesign --verify "$T/clap/Synth ($b bits).clap"
	"$T/hote" "$T/clap/Synth ($b bits).clap" | tee "$T/mesure"
	grep -q 'niveau maximum 0.8031, .*erreurs 0' "$T/mesure"
done
