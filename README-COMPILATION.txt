Cette archive contient les sources PontVST mises à jour et un script macOS d'installation des composants dans le préfixe Wine privé de PontVST.

Pour installer les composants sans reconstruire l'application :
- ouvre une fois PontVST et crée son environnement Windows ;
- ferme ton logiciel de musique ;
- double-clique sur Installer-composants-PontVST.command.

Pour utiliser le nouveau bouton de menu intégré aux sources, reconstruis PontVST.app sur un Mac avec Xcode et mingw-w64 :

    brew install mingw-w64 winetricks
    ./construire.sh
