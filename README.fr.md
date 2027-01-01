# Beyond Good & Evil – PS Vita

*[English version](README.md)*

![Le Béluga au-dessus d'Hillys](docs/images/beluga.jpg)

Un portage de **Beyond Good & Evil** (2003) sur PS Vita. Il repose sur [IRIS Engine (irisEng)](https://github.com/ka87/irisEng) de ka87, une réécriture libre du moteur du jeu : ce moteur a été amené sur la console, avec une couche d'affichage écrite pour la puce graphique de la Vita.

> **Les fichiers du jeu ne sont pas fournis.** Il te faut ta propre copie du jeu, en **version GOG**.

| | |
|---|---|
| ![En bateau, face au serpent](docs/images/serpent-vita.jpg) | ![Jade dans la grotte](docs/images/cave-vita.jpg) |
| ![Jade en ville](docs/images/town-vita.jpg) | ![En bateau, la nuit](docs/images/boat-vita.jpg) |
| ![Jade](docs/images/jade-vita.jpg) | ![Le Béluga dans l'espace](docs/images/space.jpg) |

*Ces images ont été prises sur une vraie Vita, sauf les deux du Béluga, qui viennent d'un émulateur sur PC avec le même programme et les mêmes fichiers. Celles de la ville et du bateau la nuit datent d'une version plus ancienne, avant les boutons de la Vita ; les chiffres en haut sont ceux de PSVshell.*

## Ce qu'il propose

- Le jeu entier, joué jusqu'à la fin sur une vraie Vita.
- La résolution native de la Vita, 960x544.
- **60 images par seconde à l'écran** presque partout : le jeu en calcule 30, et le portage en dessine une de plus entre chaque paire. On peut couper cette option en touchant l'écran.
- Les vrais boutons de la Vita dans les textes et les panneaux du jeu.
- Une ligne **Image** dans les options : les bandes noires de 2003, un zoom qui remplit l'écran, ou l'image entière.
- Les voix, la musique et les vidéos du jeu. Essayé en français et en anglais.

## Installation

### 1. Préparer la console

Il faut une Vita ou une PS TV modifiée (HENkaku / Ensō, voir [vita.hacks.guide](https://vita.hacks.guide)), avec environ **2,4 Go libres** sur la carte mémoire.

**Autorise les homebrews « unsafe »** : application **Paramètres** de la Vita, **Paramètres HENkaku**, coche **Activer les homebrews unsafe**. Sans cela, le jeu ne se lance pas.

Aucun autre plugin n'est nécessaire pour lancer le jeu. Deux sont conseillés ; le jeu a été joué et mesuré avec eux :

- [CapUnlocker](https://github.com/GrapheneCt/CapUnlocker), qui ouvre le quatrième cœur aux jeux ;
- [PSVshell](https://github.com/Electry/PSVshell), qui peut monter le processeur à 500 MHz.

---

### 2. Récupérer les fichiers

| | |
|---|---|
| Le jeu | *Beyond Good & Evil*, [version GOG](https://www.gog.com/game/beyond_good_and_evil), installé sur ton PC. C'est la seule version essayée ; l'édition 20e anniversaire ne convient pas. |
| irisEng | `irisEng-windows-release-x64-0.2.3.zip`, sur [sa page](https://github.com/ka87/irisEng/releases/tag/version_0_2_3). Il contient les scripts du jeu, que l'étape suivante compile. |

---

### 3. Préparer les fichiers pour la Vita (PC Windows)

Un petit programme met tout au bon endroit. Il ne change pas ton jeu et ne télécharge rien. Il faut **4 Go libres** sur le PC.

#### A. Télécharger ce dépôt

Bouton vert **Code** en haut de la page, puis **Download ZIP**. Clic droit sur le ZIP, puis **Extraire tout**, dans un endroit court comme `C:\Games\bge`.

#### B. Mettre le zip d'irisEng dans le dossier `game`

Laisse-le en zip :

```
beyond-good-evil-vita-main/
├── game/        <- le zip d'irisEng va ici
├── tools/
├── README.md
└── ...
```

#### C. Ouvrir PowerShell dans `beyond-good-evil-vita-main`

Clique dans la **barre d'adresse** en haut de la fenêtre, tape seulement le mot `powershell`, puis appuie sur **Entrée**.

#### D. Coller la commande

Copie cette ligne, colle-la **dans cette fenêtre** (clic droit, ou Ctrl + V), puis appuie sur **Entrée** :

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\prepare.ps1
```

La fenêtre passe par cinq étapes, de `1/5` à `5/5`. Quand tu vois `Done`, le dossier `for-the-vita` s'ouvre tout seul. Il contient le dossier **`bgevita`** : c'est celui à copier sur la Vita.

#### Si ça ne marche pas

| Ce que tu vois | Ce qu'il faut faire |
|---|---|
| `The game was not found` | Ajoute son dossier à la fin de la commande : `-Game "D:\Jeux\Beyond Good and Evil"` |
| `There is no irisEng-windows-release zip` | Voir B. |
| `This is not the version this port was made for` | Ce n'est pas la version GOG de 2003, voir l'étape 2. |
| `Not enough free space` | Fais de la place, ou ajoute `-Out "E:\bge"` pour écrire sur un autre disque. |
| La fenêtre se ferme aussitôt | Ne double-clique pas sur `prepare.ps1` : ouvre d'abord PowerShell (C), puis colle la commande (D). |

---

### 4. Copier sur la Vita

#### A. Copier les fichiers du jeu

Avec VitaShell (USB ou FTP), copie le dossier `bgevita` (de `for-the-vita`) dans `ux0:data/`. Tu dois avoir :

```
ux0:data/bgevita/
├── sally_clean.bf
├── jade.spe
├── engine.ini
├── vita.cfg
├── BGEMakingOf.bik   (facultatif : le bonus « Making of »)
└── data/
    ├── scripts.pak
    └── fonts/
```

#### B. Installer le portage

Copie `BeyondGoodEvil.vpk` (page **Releases** de ce dépôt) sur la console et installe-le avec VitaShell.

## Commandes

Le jeu affiche lui-même les boutons de la Vita. Ce qui change par rapport à une manette de salon :

| Sur la Vita | Remplace |
|---|---|
| **R** | R2 : courir, et l'accélérateur des véhicules |
| **Toucher, moitié gauche de l'écran** | R1 : choisir un objet |
| **Toucher, moitié droite** | R3 : la vue |
| **Toucher, en haut au milieu** | active ou coupe les 60 images par seconde |

Sur la carte, **R** change le zoom.

![La carte sur une vraie Vita](docs/images/map-vita.jpg)

## Performances

![Des gardes dans la brume, sur une vraie Vita](docs/images/guards-vita.jpg)

*Sur une vraie Vita. Le nombre en haut à gauche est celui des images affichées par seconde : 30 ici, dans une des salles les plus lourdes.*

Mesuré en jouant sur une vraie Vita, processeur à 500 MHz avec CapUnlocker :

- une partie de deux heures : 29 à 30 images calculées par seconde, 60 à l'écran, presque partout ;
- brume épaisse et certains gros effets : 30 à l'écran au lieu de 60, et moins par moments dans les pires salles ;
- le premier boss : 25 à 30 images calculées.

À 444 MHz, le réglage du portage lui-même, le jeu est moins fluide ; ce n'est pas mesuré avec la version actuelle.

## Limites connues

- L'image ajoutée entre deux est une estimation : un effet qui change d'un coup peut être faux pendant un soixantième de seconde.
- On ne peut pas changer les boutons dans le jeu.
- Pas vérifié : la PS TV, la mise en veille et la reprise, les très longues parties, la collecte de toutes les perles et de tous les animaux sur la Vita.

## En cas de problème

| Ce que tu vois | À vérifier |
|---|---|
| Le jeu refuse de se lancer | « Activer les homebrews unsafe » est coché dans les Paramètres HENkaku (étape 1) |
| Le jeu se ferme aussitôt | `sally_clean.bf` et `jade.spe` sont dans `ux0:data/bgevita/` et copiés en entier |
| L'écran reste noir au démarrage | `data/scripts.pak` est bien là ; attends une minute entière |
| C'est lent | CapUnlocker est installé ; essaie 500 MHz avec PSVshell |

Pour signaler un problème, joins `ux0:data/bgevita/user/debug.log` et `affichage.log`, copiés **avant** de relancer le jeu : chaque lancement les remplace.

**Sauvegardes :** `ux0:data/bgevita/user/` (`sally.idx` et `slot0.sav` à `slot4.sav`). Copie-les ensemble avant une mise à jour. Installer une nouvelle version ne les efface pas.

## Compiler

Sous WSL (Ubuntu) ou Linux, avec [VitaSDK](https://vitasdk.org) (SDL3, FreeType, libpng, zlib) et un clang récent :

```bash
export VITASDK=/usr/local/vitasdk
bash vita/vita/video/ffmpeg.sh ffmpeg-9.1.tar.xz   # une fois : FFmpeg avec Bink seul
bash build.sh
```

Résultat : `build/BeyondGoodEvil.vpk`.

| Dossier | Contenu |
|---|---|
| `vita/` | irisEng, modifié pour la Vita (`vita/vita/` : ce qui est nouveau) |
| `port/` | la couche d'affichage : appels Direct3D 9 traduits en GXM, et les images intermédiaires |
| `tools/` | la préparation des fichiers du jeu |
| `game/` | vide : la place du zip d'irisEng |

## Remerciements

- **Michel Ancel** et **Ubisoft**, pour le jeu.
- **ka87**, pour [IRIS Engine](https://github.com/ka87/irisEng), sans qui ce portage n'existerait pas.
- **NDRWhun** et les **contributeurs de NFSCVita**, pour [UG1VITA](https://github.com/NDRWhun/UG1VITA) et la couche d'affichage dont celle-ci est partie ; les autres emprunts sont dans [THIRD_PARTY.md](port/THIRD_PARTY.md).
- Les équipes de [FFmpeg](https://ffmpeg.org), [SDL](https://libsdl.org), [FreeType](https://freetype.org) et **VitaSDK**.

## Licence

IRIS Engine et ce portage sont sous **licence publique générale GNU, version 3**, voir [LICENSE](LICENSE). La couche d'affichage de `port/` garde sa licence MIT, et les bibliothèques la leur.

Beyond Good & Evil, son nom, son logo et ses images appartiennent à Ubisoft. C'est un projet de fan, sans lien avec Ubisoft ni Sony, et non commercial.
