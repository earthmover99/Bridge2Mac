Prérequis de compilation sur macOS : Swift, outils Apple et Homebrew (brew install mingw-w64 winetricks cabextract innoextract sevenzip).
Lancer ./construire.sh pour produire construit/Bridge2Mac.app et construit/Bridge2Mac.pkg.
Ouvrir le paquet puis suivre la configuration dans Terminal. Voir COMPOSANTS-WINDOWS.md.
La première compilation télécharge Wine et vérifie son empreinte. Les suivantes utilisent vendor/.
Tests du paquet avec ./essais/autonome.sh et de l’extraction avec ./essais/extraction.sh.
