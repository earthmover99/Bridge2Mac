#!/bin/bash
set -euo pipefail
export PATH="/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"
[[ "$EUID" != 0 ]] || { echo "Lance ce script depuis ta session sans sudo."; exit 1; }
ici="$(cd "$(dirname "$0")" && pwd)"
app="/Applications/Bridge2Mac.app/Contents"
if [[ -x "$ici/../MacOS/pontcli" ]]; then
	app="$(cd "$ici/.." && pwd)"
elif [[ -x "$ici/construit/Bridge2Mac.app/Contents/MacOS/pontcli" ]]; then
	app="$ici/construit/Bridge2Mac.app/Contents"
fi
[[ -x "$app/MacOS/pontcli" ]] || { echo "Installe d’abord Bridge2Mac."; exit 1; }
echo "Configuration de Bridge2Mac pour $USER"
echo "Outils nécessaires selon ton Mac : Rosetta, Homebrew, Winetricks, cabextract, innoextract et 7-Zip."
echo "Wine privé, Visual C++ 6 SP6 et 2015–2022, polices Microsoft. Téléchargements et licences des éditeurs applicables."
echo "Ferme ton logiciel de musique et Bridge2Mac. Une autorisation administrateur peut être demandée."
read -r -p "Entrée pour continuer ou Ctrl+C pour annuler. "
cd "$HOME"
trap 'echo "Configuration interrompue. Vérifie le message ci-dessus puis relance Configurer les dépendances dans Bridge2Mac."' ERR
if [[ "$(uname -m)" == arm64 ]] && ! /usr/bin/arch -x86_64 /usr/bin/true 2>/dev/null; then
	/usr/sbin/softwareupdate --install-rosetta
fi
if ! command -v brew >/dev/null; then
	script="$(/usr/bin/mktemp)"
	trap 'rm -f "$script"' EXIT
	/usr/bin/curl -fsSL --proto '=https' --proto-redir '=https' https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh -o "$script"
	/bin/bash "$script"
fi
command -v brew >/dev/null || { echo "Homebrew introuvable après installation."; exit 1; }
manquants=()
for outil in winetricks cabextract innoextract 7zz; do
	if ! command -v "$outil" >/dev/null; then
		if [[ "$outil" == 7zz ]]; then outil=sevenzip; fi
		manquants+=("$outil")
	fi
done
if (( ${#manquants[@]} )); then brew install "${manquants[@]}"; fi
for outil in winetricks cabextract innoextract 7zz; do
	command -v "$outil" >/dev/null || { echo "Outil manquant : $outil"; exit 1; }
done
unset PONT_DOSSIER PONT_CLAP
export PONT_RESSOURCES="$app/Resources"
"$app/MacOS/pontcli" configurer
echo "Configuration terminée. Tu peux ouvrir Bridge2Mac."
