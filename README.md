<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="logo/logo-blanc.png">
    <img src="logo/logo-noir.png" alt="ATM" width="280">
  </picture>
</p>

<h1 align="center">Bridge2Mac</h1>

<p align="center">Plugins Windows VST2 dans un logiciel de musique Mac.</p>

Bridge2Mac te permet de jouer avec des **VST2 Windows 32 et 64 bits sur Mac Apple Silicon**. Pour chaque plugin, il crée un fichier `.clap` que ton logiciel de musique peut charger. Tu retrouves l’interface du plugin dans ton projet et tu peux enregistrer tes réglages avec le morceau.

Projet jeune, testé surtout sur un Mac M3 avec FL Studio 2026 et Nexus 2.

## Configuration requise

- Mac Apple Silicon. Le cœur cible macOS 12+, mais les versions incluses de cabextract et innoextract ciblent macOS 27.2 et 27.0 respectivement. Les versions antérieures ne sont pas validées.
- Rosetta sur Apple Silicon, proposée pendant la configuration
- Internet et plusieurs Go libres pour la configuration complète. Vérifie la [compatibilité de Homebrew](https://brew.sh/) avec ta version de macOS.
- un logiciel de musique qui lit le CLAP : FL Studio, Bitwig Studio, REAPER…

Ableton Live et Logic Pro ne lisent pas le CLAP et ne sont pas pris en charge. Les plugins VST3 non plus.

## Installation

[Voir le tutoriel Bridge2Mac sur YouTube](https://www.youtube.com/watch?v=tZ5lR_3K7Hk&feature=youtu.be)

[Télécharge Bridge2Mac.pkg](https://github.com/earthmover99/Bridge2Mac/releases/latest/download/Bridge2Mac.pkg) et ouvre-le.

L'installeur n'est pas certifié par Apple. S'il est bloqué, va dans Réglages Système > Confidentialité et sécurité, puis clique sur « Ouvrir quand même ».

## Utilisation

1. Termine la configuration dans Terminal après l’installation du paquet. Pour la relancer, choisis « Configuration avancée avec Homebrew… » dans Bridge2Mac.
2. Importe ton plugin selon le fichier dont tu disposes.
   - **Tu as la DLL du VST2** — Glisse le fichier `.dll` dans Bridge2Mac.
   - **Tu veux lancer l’installation complète** — Glisse le `.exe` ou le `.msi` dans la fenêtre. Wine lance l’installeur Windows.
   - **L’installeur EXE plante** — Clique sur **« Extraire un EXE… »** et sélectionne le fichier. Bridge2Mac essaie de récupérer les DLL avec innoextract puis 7-Zip, sans lancer l’installeur. Certains plugins nécessitent tout de même une installation complète.
3. Dans ton logiciel de musique, relance la recherche de plugins.

L'interrupteur à droite d'un plugin le retire du logiciel de musique sans le désinstaller. Si un plugin réclame des composants Windows, voir [COMPOSANTS-WINDOWS.md](COMPOSANTS-WINDOWS.md).

## Comment fonctionne le pont ?

Quand tu ouvres Nexus 2 dans FL Studio, **FL Studio charge `Nexus.clap` et un processus Windows séparé charge `Nexus.dll`**. La DLL reste au format Windows. Le [pont CLAP](pont/clap.c) traduit les appels de FL Studio en appels VST2 et lui renvoie le son calculé par Nexus.

```text
FL Studio sur macOS                         Hôte VST2 sous Wine
    Nexus.clap                                  Nexus.dll
        │                                           │
        ├──── notes MIDI, paramètres, tempo ────────►│
        │            mémoire partagée               │
        │◄──────────── blocs audio ─────────────────┤
```

### Au chargement

À l’import, Bridge2Mac [crée un paquet CLAP](Sources/PontCore/Plugins.swift) et y enregistre dans `pont.conf` les chemins de la DLL, de Wine et de son environnement Windows. À l’ouverture du plugin, le pont lance [l’hôte VST2](pont/host.c) 32 ou 64 bits adapté à la DLL.

**Wine** fournit les fonctions Windows dont le plugin a besoin pour accéder à ses fichiers, au registre et à son interface graphique. **Rosetta 2** traduit les instructions Intel x86-64 pour le processeur ARM64 du Mac.

### De la note au son

1. FL Studio envoie au pont un événement CLAP `NOTE_ON` avec la note, sa vélocité et sa position dans le bloc audio.
2. Le pont convertit la note en message MIDI. L’hôte Windows transmet les événements à Nexus via `effProcessEvents`.
3. Nexus calcule les échantillons du bloc via `processReplacing()`. Le pont lit le résultat en mémoire partagée et le renvoie à FL Studio pour le mixage.

Le [protocole de communication](pont/protocol.h) sépare les appels en trois canaux. Le canal `audio` transporte les demandes de traitement et les événements MIDI, `main` gère notamment l’interface graphique et `aux` reçoit les appels des autres threads du plugin. Sur Mac, quand les deux processus le permettent, ils se synchronisent directement en mémoire pour chaque bloc audio.

### Automatisation et sauvegarde

Quand tu automatises un réglage dans FL Studio, le pont traduit les changements de valeur CLAP en appels VST2 `setParameter()`. Quand tu enregistres ton projet, il récupère l’état du plugin avec `effGetChunk` et le restaure à la réouverture avec `effSetChunk`. Si le plugin ne propose pas cette fonction, le pont conserve le programme sélectionné et les valeurs individuelles des paramètres.

## Performances

Certains anciens VST2 32 bits, dont Nexus 2, utilisent les instructions x87 pour calculer le son. Leur exécution sous Rosetta peut prendre plus de temps que le délai disponible pour produire un bloc audio.

Au chargement de la DLL, [l’optimiseur x87](pont/x87.h) génère en mémoire des versions SSE2 des fonctions compatibles. Il utilise les registres XMM pour reproduire les calculs de la pile x87 et sélectionne la version adaptée au mode de précision et d’arrondi du plugin. Pour les modes non pris en charge, il conserve le calcul x87 d’origine. **Le fichier DLL sur disque reste intact.**

À **44,1 kHz**, un bloc de **512 échantillons** représente environ **11,6 ms** de son. Si le calcul dépasse régulièrement ce délai, des craquements peuvent apparaître. Le tableau indique la part de ce délai utilisée sur un Mac M3.

| | Sans conversion | Avec conversion |
|---|---|---|
| 2 instances de Nexus 2, son par défaut | 240 % (≈ 27,9 ms) | 10 % (≈ 1,2 ms) |

Dans cet essai, le calcul a pris **24 fois moins de temps**. Sur les 194 presets de Nexus 2 comparés, les échantillons obtenus étaient identiques au bit près avec et sans optimisation. Le gain peut varier selon le plugin et le Mac.

## Dépannage

- Le plugin ne s'ouvre pas : le bouton « Tester » affiche la raison.
- Le son semble faux : lance le logiciel de musique avec `PONT_X87=0` pour couper la conversion.
- Journal : `$TMPDIR/bridge2mac.log`, plus détaillé avec `VB_DEBUG=1`.

Les fichiers sont dans `~/Library/Application Support/PontVST` et les ponts dans `/Library/Audio/Plug-Ins/CLAP` (ou `~/Library/Audio/Plug-Ins/CLAP/PontVST` si le dossier système n'est pas accessible). PontVST est l'ancien nom du projet.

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
