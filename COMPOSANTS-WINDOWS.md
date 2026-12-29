# Configuration de Bridge2Mac

Le paquet copie Bridge2Mac dans Applications. Il contient Wine 11.23, Winetricks, cabextract, innoextract et 7-Zip. Quand Rosetta est disponible, il prépare le disque Windows du compte actif pendant l’installation. Il ouvre ensuite Terminal pour terminer la configuration. Ferme Bridge2Mac et ton logiciel de musique, puis valide avec Entrée. Les demandes de mot de passe et les licences restent interactives. Si Terminal ne s’ouvre pas ou si tu interromps l’installation, choisis **Configuration avancée avec Homebrew** dans le menu Environnement. Si Rosetta manque, le bouton d’installation de Rosetta apparaît à l’accueil après la première tentative.

Le script vérifie Rosetta sur Apple Silicon, installe [Homebrew](https://brew.sh/) si nécessaire, puis demande à Homebrew les outils manquants parmi Winetricks, cabextract, innoextract et sevenzip. Une connexion Internet et un système compatible avec Homebrew sont nécessaires. La configuration complète peut nécessiter plusieurs Go, notamment pour les outils de développement Apple.

Bridge2Mac vérifie l’empreinte de l’archive Wine intégrée et initialise son propre préfixe dans `~/Library/Application Support/PontVST/Windows`. Wine installe Wine Mono pour les programmes .NET, et Winetricks installe Visual C++ 6 SP6, Visual C++ 2015–2022 et les polices Microsoft de base dans ce préfixe. Certains plugins nécessitent des composants supplémentaires fournis par leur éditeur. La fin de l’installation du paquet ne garantit pas la fin de cette étape. Attends le message de réussite dans Terminal.

## Choisir une méthode d’import

- **Extraire un EXE** cherche des VST2 avec innoextract puis 7-Zip, sans lancer le programme. Laisse les fichiers .bin voisins en place. L’arborescence extraite est conservée pour les banques et les DLL auxiliaires.
- **Ajouter** ou le glisser-déposer exécute l’installeur sous Wine. Utilise cette méthode pour les installateurs qui enregistrent des composants ou dont le contenu ne peut pas être extrait. N’utilise que des plugins de confiance. Le chargement du plugin exécute son code.

Le mode extraction ne recrée pas les clés de registre, les emplacements Windows personnalisés ni les étapes d’activation de l’éditeur.
