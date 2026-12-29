#!/bin/zsh
set -eu
setopt extendedglob
umask 077
base="$HOME/Library/Application Support/PontVST"
export WINEPREFIX="$base/Windows"
wine="$base/wine-11.23/Wine Devel.app/Contents/Resources/wine/bin/wine"
[[ -x "$wine" && -d "$WINEPREFIX/drive_c" ]] || { echo "Wine 11.23 de Bridge2Mac est introuvable."; exit 1; }
# si tas pas glissé de fichier ca te demande den choisir un
src=${1:-}
if [[ -z "$src" ]]; then
  src=$(osascript -e 'POSIX path of (choose file with prompt "Choisis un installateur Windows de confiance (.exe ou .msi)")') || exit 0
fi
src=${src:a}
ext=${src:e:l}
[[ -f "$src" && ( "$ext" == exe || "$ext" == msi ) ]] || { echo "Choisis un fichier .exe ou .msi."; exit 1; }
name=${src:t}
root="$WINEPREFIX/drive_c"
parent="$root/pont/lancements"
mkdir -p "$parent"
run=$(mktemp -d "$parent/test.XXXXXXXX")
if [[ "$src" == "$root/"* ]]; then
  program="$src"
else
  mkdir "$run/app"
  cp "$src" "$run/app/"
  for f in "${src:r}"*.(#i)(bin|cab)(N.) "$src.config"(N.) "${src:h}/Installer Data"(N/); do
    [[ -L "$f" ]] || cp -R "$f" "$run/app/"
  done
  program="$run/app/$name"
fi
cd "${program:h}"
export WINEDLLOVERRIDES='winemenubuilder.exe=d'
export WINEDEBUG='-all,err+all,+loaddll'
rel=${program#"$root/"}
target="C:\\${rel//\//\\}"
args=("$target")
if [[ "$ext" == msi ]]; then args=(msiexec /i "$target"); fi
echo "Ouverture de $name dans Bridge2Mac…"
echo "Journal conservé dans $run"
code=0
"$wine" "${args[@]}" >"$run/wine.log" 2>&1 || code=$?
if (( code )); then
  echo "Le programme a renvoyé le code $code."
  grep -Ei 'err:|unhandled' "$run/wine.log" | grep -vi winemenubuilder | tail -6 || true
else
  echo "Programme fermé avec le code 0."
fi
exit "$code"
