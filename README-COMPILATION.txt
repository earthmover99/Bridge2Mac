Cette archive contient les sources Bridge2Mac mises à jour et un script macOS d'installation des composants dans le préfixe Wine privé de Bridge2Mac.

Pour installer les composants sans reconstruire l'application :
- ouvre une fois Bridge2Mac et crée son environnement Windows ;
- ferme ton logiciel de musique ;
- double-clique sur Installer-composants.command.

Pour utiliser le nouveau bouton de menu intégré aux sources, reconstruis Bridge2Mac.app sur un Mac avec Xcode et mingw-w64 :

    brew install mingw-w64 winetricks
    ./construire.sh
