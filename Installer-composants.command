#!/bin/bash
set -euo pipefail

ROOT="$HOME/Library/Application Support/PontVST"
PREFIX="$ROOT/Windows"
WINE="$ROOT/wine-11.23/Wine Devel.app/Contents/Resources/wine/bin/wine"
WINESERVER="$(dirname "$WINE")/wineserver"

export PATH="/opt/homebrew/bin:/usr/local/bin:/opt/homebrew/sbin:/usr/local/sbin:/usr/bin:/bin:${PATH:-}"

pause() {
  printf '\nAppuie sur Entrée pour fermer cette fenêtre...'
  read -r _ || true
}
fail() {
  printf '\nERREUR : %s\n' "$1"
  pause
  exit 1
}

BREW=""
for candidate in /opt/homebrew/bin/brew /usr/local/bin/brew; do
  if [[ -x "$candidate" ]]; then BREW="$candidate"; break; fi
done
[[ -n "$BREW" ]] || fail "Homebrew est nécessaire pour installer Winetricks. Installe Homebrew depuis https://brew.sh puis relance ce fichier."

[[ -d "$PREFIX/drive_c" ]] || fail "L'environnement Windows de Bridge2Mac n'existe pas encore. Ouvre Bridge2Mac et clique d'abord sur « Créer l'environnement », puis relance ce fichier."
[[ -x "$WINE" ]] || fail "Wine 11.23 n'a pas été trouvé dans les fichiers de Bridge2Mac : $WINE. Ouvre Bridge2Mac et vérifie que l'environnement a bien été créé."
[[ -x "$WINESERVER" ]] || fail "Le wineserver de Bridge2Mac est introuvable : $WINESERVER."

if ! command -v winetricks >/dev/null 2>&1 || ! command -v cabextract >/dev/null 2>&1; then
  printf 'Installation de Winetricks et de ses outils nécessaires avec Homebrew...\n'
  "$BREW" install winetricks
fi

WINETRICKS="$(command -v winetricks || true)"
[[ -n "$WINETRICKS" ]] || fail "Winetricks n'a pas été installé correctement."
command -v cabextract >/dev/null 2>&1 || fail "cabextract est introuvable. Essaie dans Terminal : brew install cabextract"

printf '\nCe script va ajouter dans le préfixe privé de Bridge2Mac :\n'
printf '  • Visual C++ 6 SP6\n  • Visual C++ 2015–2022\n  • Polices Microsoft de base\n\n'
printf 'Ferme ton logiciel de musique et tous les plugins Bridge2Mac avant de continuer.\n'
read -r -p 'Quand tout est fermé, appuie sur Entrée pour installer. (Ctrl+C pour annuler) '

export WINE WINEPREFIX="$PREFIX" WINESERVER
export WINEDEBUG="-all"

"$WINETRICKS" -q vcrun6sp6 vcrun2022 corefonts

printf '\nInstallation terminée dans le préfixe privé de Bridge2Mac.\n'
printf 'Tu peux maintenant relancer Bridge2Mac et réessayer ton installateur.\n'
pause
