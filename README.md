# PontVST

**Utilise tes plugins Windows VST2 (32 et 64 bits) dans un logiciel de musique sur Mac.**

PontVST installe Wine dans un dossier à part, y range tes plugins Windows, et crée pour chacun un plugin **CLAP** que ton logiciel de musique charge comme un plugin Mac.

> **Projet jeune.** Testé surtout sur un Mac M3, avec FL Studio 2026 et Nexus 2 (32 bits). D'autres plugins peuvent ne pas marcher.

## Ce que ça fait

- **Glisser-déposer** : un plugin `.dll` ou un installeur `.exe` / `.msi`.
- **32 et 64 bits** : même les vieux plugins 32 bits.
- **Interface intégrée** : la fenêtre du plugin s'affiche dans celle du logiciel de musique.
- **Vieux plugins accélérés** : voir [Performances](#performances).
- **Bouton Tester** : ouvre un plugin sans passer par le logiciel de musique.
- **Sauvegardes** : enregistre l'environnement Windows et reviens en arrière.

## Il te faut

- macOS 12 ou plus récent (14.4 ou plus conseillé, pour une meilleure synchronisation audio)
- sur Apple Silicon, Rosetta :

  ```bash
  softwareupdate --install-rosetta
  ```

- environ 1 Go libre (Wine 11.23 est téléchargé au premier lancement : 226 Mo)
- un logiciel de musique qui lit le **CLAP**, comme FL Studio, Bitwig Studio ou REAPER

Ableton Live et Logic Pro ne lisent pas le CLAP : ils ne sont **pas pris en charge** pour l'instant.

## Installation

### Application prête (Apple Silicon)

1. Télécharge `PontVST-0.1-AppleSilicon.pkg` dans les **Releases** du dépôt et ouvre-le.
2. L'installeur n'est pas certifié par Apple : macOS le bloque la première fois. Va dans **Réglages Système > Confidentialité et sécurité** et clique sur **Ouvrir quand même**.
3. Suis l'installeur : `PontVST.app` est placée dans **Applications**.

Le fichier `.zip` contient la même application, à glisser soi-même dans **Applications**.

### Construire soi-même

Il faut Xcode et [Homebrew](https://brew.sh) :

```bash
brew install mingw-w64
```

Puis, dans le dossier du projet :

```bash
./construire.sh
```

L'application est créée dans `construit/PontVST.app`.

## Utilisation

1. Ouvre PontVST et clique sur **Créer l'environnement**.
2. Glisse ton plugin ou son installeur dans la fenêtre. Pour une image ISO, ouvre-la d'abord dans le Finder, puis choisis le `.exe` ou le `.msi`.
3. Vérifie que **Actif sur Mac** est allumé à côté du plugin.
4. Dans ton logiciel de musique, relance la recherche de plugins.

Les gestionnaires de licences installés apparaissent dans **Programmes installés**.

Si un installeur ou un plugin réclame des composants Windows (Visual C++, polices), regarde [COMPOSANTS-WINDOWS.md](COMPOSANTS-WINDOWS.md).

## Performances

Les vieux plugins 32 bits calculent souvent leur son avec le **x87**, un ancien jeu d'instructions que Rosetta exécute environ 20 fois plus lentement que le SSE. Au chargement, PontVST convertit ces fonctions en SSE2, en mémoire seulement : le fichier `.dll` n'est jamais modifié.

Part du temps disponible utilisée par Nexus 2 sur un Mac M3 (blocs de 512, 44,1 kHz) :

| Cas | Sans conversion | Avec conversion |
|---|---|---|
| 2 Nexus, son par défaut | 240 % (le son craque) | 10 % |
| 5 Nexus, son par défaut | non mesuré | 24 % |
| Preset « CL Angels Harp », mélodie | environ 410 % (le son craque) | 22 % |

Le son a été comparé à celui du code d'origine sur 194 presets de Nexus 2, à 44,1 et 48 kHz : **aucune différence, au bit près**. Cela ne garantit pas le même résultat avec tous les plugins. Une fonction que le convertisseur ne comprend pas reste telle quelle : juste, mais lente.

## Comment ça marche

```
Logiciel de musique (Mac)
        │  CLAP
        ▼
  Plugin.clap ── mémoire partagée ──► vst2bridge-host32/64.exe (sous Wine)
                                              │  VST2
                                              ▼
                                         Plugin.dll
```

| Dossier | Contenu |
|---|---|
| `Sources/PontVST` | la fenêtre de l'application |
| `Sources/PontCore` | Wine, l'environnement Windows, la création des plugins |
| `Sources/pont` | `pontcli`, la version en ligne de commande |
| `pont/` | le pont CLAP ↔ VST2, dérivé de VST2Bridge |
| `pont/x87.h` | le convertisseur x87 → SSE2 |
| `essais/` | les essais complets et les mesures |

Emplacement des fichiers sur le Mac :

- environnement Windows : `~/Library/Application Support/PontVST`
- plugins créés : `~/Library/Audio/Plug-Ins/CLAP/PontVST`

## Dépannage

- **Le plugin n'apparaît pas** : vérifie que **Actif sur Mac** est allumé, puis relance la recherche de plugins.
- **Le plugin ne s'ouvre pas** : essaie le bouton **Tester**, qui affiche la raison de l'échec.
- **L'interface reste vide** : au bout de 4 secondes, un bouton **Ouvrir l'interface du VST** apparaît.
- **Le son semble faux** : lance ton logiciel de musique avec `PONT_X87=0` pour couper la conversion x87, et signale le plugin et le preset.
- **Journal** : `$TMPDIR/vst2bridge.log`. Avec `VB_DEBUG=1`, il contient aussi les messages de Wine.

## Tests

```bash
swift test
```

Essai complet dans un dossier provisoire, après `./construire.sh` (télécharge Wine) :

```bash
essais/essai.sh
```

Le convertisseur x87 a son propre test : `make -C pont x87test` crée `pont/test/x87test.exe`, à lancer sous Wine depuis `pont/test`.

## Limites

- VST2 seulement : pas de VST3 Windows.
- Sortie CLAP seulement : pas encore de VST3 ni d'AU pour Ableton Live et Logic Pro.
- Certaines protections et certains installeurs ne fonctionnent pas sous Wine.

## Licence et crédits

PontVST est sous licence **LGPL-3.0** : voir [LICENSE](LICENSE).

- `pont/` est une version modifiée de [VST2Bridge](https://github.com/NightFright2k19/VST2Bridge) (commit `a885f0b`), sous la même licence.
- `pont/clap/` contient les en-têtes de [CLAP](https://github.com/free-audio/clap), sous licence MIT.
- Wine est téléchargé depuis [macOS_Wine_builds](https://github.com/Gcenx/macOS_Wine_builds), de Gcenx. Il n'est pas inclus dans ce dépôt.

Aucun plugin n'est fourni. Utilise uniquement des plugins dont tu possèdes la licence.

VST est une marque de Steinberg Media Technologies GmbH. Nexus est une marque de reFX. PontVST n'est lié ni à l'un ni à l'autre.
