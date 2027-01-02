# Beyond Good & Evil – PS Vita

*[English version](README.md)*

![Jade et Pey'j](docs/images/cover.jpg)

Un portage de **Beyond Good & Evil** (2003) sur PS Vita. Il repose sur [IRIS Engine (irisEng)](https://github.com/ka87/irisEng) de ka87, une réécriture libre du moteur du jeu : ce moteur a été amené sur la console, avec une couche d'affichage écrite pour la puce graphique de la Vita.

> **Les fichiers du jeu ne sont pas fournis.** Il te faut ta propre copie du jeu, en **version GOG**.

| | |
|---|---|
| ![En bateau, face au serpent](docs/images/serpent-vita.jpg) | ![Jade dans la grotte](docs/images/cave-vita.jpg) |
| ![Jade en ville](docs/images/town-vita.jpg) | ![Jade face au soleil](docs/images/sunrise-vita.jpg) |
| ![Jade](docs/images/jade-vita.jpg) | ![Le Béluga dans l'espace](docs/images/space.jpg) |

*Ces images ont été prises sur une vraie Vita.*

## Ce qu'il propose

- Le jeu entier, joué jusqu'à la fin sur une vraie Vita.
- La résolution native de la Vita, 960x544.
- **60 images par seconde à l'écran** presque partout : le jeu en calcule 30, et le portage en dessine une de plus entre chaque paire. On peut couper cette option en touchant l'écran.
- Les vrais boutons de la Vita dans les textes et les panneaux du jeu.
- Une ligne **Image** dans les options : les bandes noires de 2003, un zoom qui remplit l'écran, ou l'image entière.
- Les voix, la musique et les vidéos du jeu. Essayé en français et en anglais.

## Installation

Il te faut :

- une Vita ou une PS TV modifiée (HENkaku / Ensō, voir [vita.hacks.guide](https://vita.hacks.guide)) avec VitaShell et **2,4 Go libres** sur la carte mémoire ;
- le plugin [CapUnlocker](https://github.com/GrapheneCt/CapUnlocker) : **il te le faut pour avoir les mêmes performances**. Il ouvre le quatrième cœur de la Vita aux jeux ;
- *Beyond Good & Evil*, [version GOG de 2003](https://www.gog.com/game/beyond_good_and_evil), installé sur un PC Windows 10 ou 11. L'édition 20e anniversaire ne convient pas.

### 1. Prépare la Vita

Une seule fois : **Paramètres**, **Paramètres HENkaku**, coche **Activer les homebrews unsafe**. Sans cela, le jeu ne se lance pas.

Ouvre ensuite **VitaShell** et choisis comment les fichiers vont passer. **SELECT** lance soit l'USB, soit le FTP ; pour changer, appuie sur **START** dans VitaShell et cherche le réglage de la **touche SELECT**.

- **Par câble USB** : branche la Vita au PC, appuie sur **SELECT**.
- **En Wi-Fi** : la Vita et le PC sur le même réseau, appuie sur **SELECT**. VitaShell affiche une adresse, par exemple `192.168.1.20:1337` : note-la.

Laisse VitaShell sur cet écran jusqu'à la fin de la copie.

### 2. Lance le programme sur le PC

1. Télécharge **les deux fichiers** de la page **Releases**, **`BeyondGoodEvil-Vita-Installer.exe`** et **`BeyondGoodEvil.vpk`**, dans le même dossier. Ouvre ensuite l'installateur : il trouve le VPK à côté de lui.
2. **Ton jeu** : le dossier est normalement trouvé tout seul. Sinon, clique sur **Parcourir...** et choisis celui qui contient `sally_clean.bf`.
3. **Ta Vita** : en USB, le programme affiche « Vita trouvée ». En Wi-Fi, choisis la deuxième ligne et tape l'adresse affichée par VitaShell.
4. Clique sur **Installer** et attends le message « C'est presque fini ».

![La fenêtre du programme](docs/images/installer.png)

La fenêtre est en français sur un Windows français, en anglais ailleurs. Le programme ne change rien à ton jeu. Il télécharge seulement [irisEng](https://github.com/ka87/irisEng/releases/tag/version_0_2_3) (138 Mo), depuis sa page officielle. Il lui faut 1,5 Go libres sur le PC pendant le travail.

Windows peut afficher « Windows a protégé votre ordinateur », parce que le programme n'est pas signé : **Informations complémentaires**, puis **Exécuter quand même**. Son code est dans [`tools/installer`](tools/installer/Installer.cs).

Quelques antivirus peuvent le signaler : 3 sur 70 [sur VirusTotal](https://www.virustotal.com/gui/file/90cea2ccfca4f5b109e8680530fbbdc42233f52f26a1bf0e261d0fb5dc39582b) le 2 janvier 2027, avec des noms généraux et aucun virus connu. Nous pensons que ce sont de fausses alertes : le programme est récent, n'est pas signé, télécharge irisEng et copie des fichiers par le réseau. SHA-256 de l'installateur : `90cea2ccfca4f5b109e8680530fbbdc42233f52f26a1bf0e261d0fb5dc39582b`. Si tu préfères ne pas le lancer, suis les étapes sans l'installateur, plus bas.

### 3. Termine sur la Vita

1. Quitte l'écran USB ou FTP de VitaShell avec **Rond**.
2. Ouvre `ux0:`, puis **`BeyondGoodEvil.vpk`**, et accepte l'installation.
3. Lance le jeu depuis sa bulle.

### Mettre à jour

Refais la même chose avec les deux nouveaux fichiers. L'installateur ne copie que ce qui manque ou a changé, et garde tes sauvegardes et tes réglages. Réinstalle ensuite `BeyondGoodEvil.vpk` avec VitaShell.

### Pas de Vita sous la main ?

Choisis **Plus tard** : le programme met tout dans un dossier du PC. **Prends un autre dossier que celui où se trouvent l'installateur et le VPK**, sinon il s'arrête en disant que le VPK est utilisé. Copie son dossier `bgevita` dans `ux0:data/` et installe le VPK quand tu peux.

**Il te faut [CapUnlocker](https://github.com/GrapheneCt/CapUnlocker)** pour avoir les performances décrites ici : il ouvre le quatrième cœur de la Vita aux jeux. Sans lui le jeu démarre, mais il est plus lent. [PSVshell](https://github.com/Electry/PSVshell) est facultatif : il peut monter le processeur à 500 MHz.

<details>
<summary>Sans le programme, à la main</summary>

Télécharge ce dépôt (**Code**, **Download ZIP**), mets `irisEng-windows-release-x64-0.2.3.zip` dans son dossier `game`, ouvre PowerShell dans le dossier du dépôt et lance :

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\prepare.ps1
```

Ajoute `-Game "D:\Jeux\Beyond Good and Evil"` si le jeu n'est pas trouvé. Copie ensuite le dossier `for-the-vita\bgevita` dans `ux0:data/`, et installe `BeyondGoodEvil.vpk` (page **Releases**) avec VitaShell.

</details>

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

## Limites connues

- La brume épaisse, certains gros effets et le premier boss sont plus lents : environ 27 à 29 images calculées par seconde au boss, moins dans ses moments les plus lourds, au lieu de 30.
- L'image ajoutée entre deux est une estimation : un effet qui change d'un coup peut être faux pendant un soixantième de seconde.
- On ne peut pas changer les boutons dans le jeu.
- Pas vérifié : la PS TV, la mise en veille et la reprise, les très longues parties, la collecte de toutes les perles et de tous les animaux sur la Vita.

## En cas de problème

| Ce que tu vois | À vérifier |
|---|---|
| « En attente de la Vita » | VitaShell est sur son écran USB, et le câble transmet les données, pas seulement le courant ; sinon, passe par le Wi-Fi |
| « La Vita ne répond pas » | L'écran FTP de VitaShell est ouvert, l'adresse est celle qu'il affiche, et les deux sont sur le même réseau |
| « Ce n'est pas la bonne version du jeu » | Il faut la version GOG de 2003, pas l'édition 20e anniversaire |
| Le VPK est utilisé par un autre processus | Avec **Plus tard**, prends un autre dossier que celui où se trouvent l'installateur et le VPK |
| La copie s'est arrêtée | Clique de nouveau sur **Installer** : ce qui est déjà copié en entier n'est pas recopié |
| Le jeu refuse de se lancer | « Activer les homebrews unsafe » est coché dans les Paramètres HENkaku |
| Le jeu se ferme aussitôt | `sally_clean.bf` et `jade.spe` sont dans `ux0:data/bgevita/` et copiés en entier |
| L'écran reste noir au démarrage | `data/scripts.pak` est bien là ; attends une minute entière |
| C'est lent | Il te faut CapUnlocker : vérifie qu'il est installé ; puis essaie 500 MHz avec PSVshell |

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
| `tools/` | le programme d'installation et la préparation des fichiers du jeu |
| `game/` | vide : la place du zip d'irisEng |

## Remerciements

- **Michel Ancel** et **Ubisoft**, pour le jeu.
- **ka87**, pour [IRIS Engine](https://github.com/ka87/irisEng), sans qui ce portage n'existerait pas.
- **NDRWhun** et les **contributeurs de NFSCVita**, pour [UG1VITA](https://github.com/NDRWhun/UG1VITA) et la couche d'affichage dont celle-ci est partie ; les autres emprunts sont dans [THIRD_PARTY.md](port/THIRD_PARTY.md).
- Les équipes de [FFmpeg](https://ffmpeg.org), [SDL](https://libsdl.org), [FreeType](https://freetype.org) et **VitaSDK**.

## Licence

IRIS Engine et ce portage sont sous **licence publique générale GNU, version 3**, voir [LICENSE](LICENSE). La couche d'affichage de `port/` garde sa licence MIT, et les bibliothèques la leur.

Beyond Good & Evil, son nom, son logo et ses images appartiennent à Ubisoft. C'est un projet de fan, sans lien avec Ubisoft ni Sony, et non commercial.
