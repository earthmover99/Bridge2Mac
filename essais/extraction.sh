#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
export PONT_DOSSIER="$T/pont" PONT_CLAP="$T/clap" PONT_RESSOURCES="$PWD/construit/Bridge2Mac.app/Contents/Resources"
cli="$PWD/construit/Bridge2Mac.app/Contents/MacOS/pontcli"
vin="$PONT_DOSSIER/wine-11.23/Wine Devel.app/Contents/Resources/wine/bin"
mkdir -p "$vin" "$PONT_DOSSIER/Windows/drive_c/pont" "$T/data/32" "$T/data/64"
touch "$PONT_DOSSIER/Windows/system.reg" "$PONT_DOSSIER/Windows/drive_c/pont/"{vst2bridge-host32.exe,vst2bridge-host64.exe,pont-natif.dylib}
printf '#!/bin/sh\nexit 99\n' > "$vin/wine"
chmod +x "$vin/wine"
i686-w64-mingw32-gcc -shared -o "$T/data/32/Synth.dll" pont/test/fakevst.c -static-libgcc
x86_64-w64-mingw32-gcc -shared -o "$T/data/64/Synth.dll" pont/test/fakevst.c -static-libgcc
echo preset > "$T/data/Banque.txt"
(cd "$T" && zip -qr data.zip data)
cat pont/preview64.exe "$T/data.zip" > "$T/Setup test.exe"
"$cli" extraire "$T/Setup test.exe"
"$cli" ponts
for b in 32 64; do codesign --verify "$PONT_CLAP/Synth ($b bits).clap"; done
cmp "$T/data/Banque.txt" "$PONT_DOSSIER/Windows/drive_c/Program Files/VSTPlugins/Setup test/data/Banque.txt"
if "$cli" extraire "$PWD/pont/preview64.exe"; then exit 1; fi
echo "Extraction vérifiée."
