# Composants Windows dans PontVST

PontVST utilise son propre préfixe Wine dans `~/Library/Application Support/PontVST/Windows`. Les composants installés ici ne sont donc pas ajoutés au préfixe Wine par défaut du Mac.

## Installation immédiate

1. Ouvre PontVST et crée l'environnement Windows si ce n'est pas déjà fait.
2. Ferme ton logiciel de musique et les plugins PontVST en cours d'utilisation.
3. Double-clique sur `Installer-composants-PontVST.command` et suis les indications du Terminal.

Le script installe Winetricks avec Homebrew si nécessaire, puis lance Winetricks avec le Wine embarqué par PontVST et le bon `WINEPREFIX`. Il installe `vcrun6sp6`, `vcrun2022` et `corefonts`.

## Nouveau bouton dans les sources

Les sources Swift incluent également une commande **Environnement > Installer les composants Windows**. Pour obtenir ce bouton dans l'application, reconstruis PontVST sur un Mac avec Xcode et mingw-w64 :

```sh
brew install mingw-w64 winetricks
./construire.sh
```

Ces composants améliorent la compatibilité de certains installateurs et plugins, mais ne garantissent pas que tous les logiciels Windows fonctionneront. En particulier, une erreur mentionnant `isskin.dll` peut provenir de l'installateur lui-même (fichier absent ou extraction défectueuse) et ne sera pas nécessairement corrigée par ces composants.
