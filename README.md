<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="logo/logo-blanc.png">
    <img src="logo/logo-noir.png" alt="ATM" width="280">
  </picture>
</p>

<h1 align="center">Bridge2Mac</h1>

<p align="center">Plugins Windows VST2 dans un logiciel de musique Mac.</p>

Bridge2Mac installe Wine dans un dossier à part, y range tes plugins Windows et crée pour chacun un plugin CLAP. Il gère les plugins 32 et 64 bits et affiche leur interface dans la fenêtre du logiciel de musique.

Projet jeune, testé surtout sur un Mac M3 avec FL Studio 2026 et Nexus 2.

## Configuration requise

- Mac Apple Silicon. Le cœur cible macOS 12+, mais les versions incluses de cabextract et innoextract ciblent macOS 27.2 et 27.0 respectivement. Les versions antérieures ne sont pas validées.
- Rosetta sur Apple Silicon, proposée pendant la configuration
- Internet et plusieurs Go libres pour la configuration complète. Vérifie la [compatibilité de Homebrew](https://brew.sh/) avec ta version de macOS.
- un logiciel de musique qui lit le CLAP : FL Studio, Bitwig Studio, REAPER…

Ableton Live et Logic Pro ne lisent pas le CLAP et ne sont pas pris en charge. Les plugins VST3 non plus.

## Installation

[Voir le tutoriel Bridge2Mac sur YouTube](https://www.youtube.com/watch?v=tZ5lR_3K7Hk&feature=youtu.be)

Télécharge le fichier `.pkg` dans les Releases et ouvre-le.

L'installeur n'est pas certifié par Apple. S'il est bloqué, va dans Réglages Système > Confidentialité et sécurité, puis clique sur « Ouvrir quand même ».

## Utilisation

1. Termine la configuration dans Terminal après l’installation du paquet. Pour la relancer, choisis « Configuration avancée avec Homebrew… » dans Bridge2Mac.
2. Glisse un plugin (`.dll`) ou un installeur (`.exe`, `.msi`) dans la fenêtre.
   Pour importer un VST2 sans exécuter son installeur, choisis « Extraire un EXE… ».
3. Dans ton logiciel de musique, relance la recherche de plugins.

L'interrupteur à droite d'un plugin le retire du logiciel de musique sans le désinstaller. Si un plugin réclame des composants Windows, voir [COMPOSANTS-WINDOWS.md](COMPOSANTS-WINDOWS.md).

## Performances

Les vieux plugins 32 bits calculent leur son avec le x87, que Rosetta exécute très lentement. Bridge2Mac convertit ce code en SSE2 au chargement, sans modifier le fichier du plugin.

Temps de calcul utilisé par Nexus 2 sur un Mac M3 (blocs de 512, 44,1 kHz). Au-delà de 100 %, le son craque.

| | Sans conversion | Avec conversion |
|---|---|---|
| 2 Nexus, son par défaut | 240 % | 10 % |

Le son est identique au bit près à celui du code d'origine sur les 194 presets de Nexus 2 comparés.

## Dépannage

- Le plugin ne s'ouvre pas : le bouton « Tester » affiche la raison.
- Le son semble faux : lance le logiciel de musique avec `PONT_X87=0` pour couper la conversion.
- Journal : `$TMPDIR/vst2bridge.log`, plus détaillé avec `VB_DEBUG=1`.

Les fichiers sont dans `~/Library/Application Support/PontVST` et `~/Library/Audio/Plug-Ins/CLAP/PontVST`. PontVST est l'ancien nom du projet.

## Construire

Il faut les outils de développement Apple et Homebrew (`brew install mingw-w64 winetricks cabextract innoextract sevenzip`).

```bash
./construire.sh
```

Le script produit `construit/Bridge2Mac.app` et `construit/Bridge2Mac.pkg`.

Test du paquet et du son sur un disque Windows vierge avec `essais/autonome.sh`.

Tests : `swift test`, `essais/extraction.sh`, puis `essais/essai.sh` pour un essai complet dans un dossier provisoire.

## Licence

[LGPL-3.0](LICENSE). Le dossier `pont/` est une version modifiée de [VST2Bridge](https://github.com/NightFright2k19/VST2Bridge) (commit `a885f0b`). `pont/clap/` contient les en-têtes de [CLAP](https://github.com/free-audio/clap), sous licence MIT. Wine vient de [macOS_Wine_builds](https://github.com/Gcenx/macOS_Wine_builds).

La licence ne couvre pas le logo ATM. Aucun plugin n'est fourni : utilise ceux dont tu possèdes la licence.

VST est une marque de Steinberg Media Technologies GmbH, Nexus une marque de reFX. Bridge2Mac n'est lié ni à l'un ni à l'autre.
