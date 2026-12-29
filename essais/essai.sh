#!/bin/bash
# Essai complet dans un dossier provisoire : Wine, environnement, plugin d'essai en 32 et 64 bits, son.
# Ne touche ni au vrai environnement ni aux vrais plugins. Télécharge Wine (226 Mo).
set -euo pipefail
cd "$(dirname "$0")/.."
T="$(mktemp -d)"; mkdir "$T/dll"
# tout se passe dans un dossier a part, ca touche pas a tes vrais plugins
export PONT_DOSSIER="$T/pont" PONT_CLAP="$T/clap" PONT_RESSOURCES="$PWD/construit/Bridge2Mac.app/Contents/Resources"
CLI="construit/Bridge2Mac.app/Contents/MacOS/pontcli"
x86_64-w64-mingw32-gcc -O2 -Ipont -shared -o "$T/dll/essai64.dll" pont/test/fakevst.c -static-libgcc
i686-w64-mingw32-gcc -O2 -Ipont -shared -o "$T/dll/essai32.dll" pont/test/fakevst.c -static-libgcc
clang -O2 -Wall -o "$T/hote" essais/hote.c
"$CLI" preparer
for b in 64 32; do "$CLI" ajouter "$T/dll/essai$b.dll"; done
"$CLI" ponts; "$CLI" liste
for b in 64 32; do codesign --verify "$T/clap/essai$b.clap"; "$T/hote" "$T/clap/essai$b.clap"; done
test ! -e "$PONT_DOSSIER/Windows/dosdevices/z:" && echo "pas de lecteur Z: : ok"
echo "TOUT EST BON. Dossier d'essai à supprimer : $T"
