# Beyond Good & Evil – PS Vita

*[Version française](README.fr.md)*

![The Beluga over Hillys](docs/images/beluga.jpg)

A port of **Beyond Good & Evil** (2003) to the PS Vita. It is built on [IRIS Engine (irisEng)](https://github.com/ka87/irisEng) by ka87, an open-source reimplementation of the game's engine: that engine was brought to the console, with a display layer written for the Vita's graphics chip.

> **The game files are not included.** You need your own copy of the game, the **GOG version**.

| | |
|---|---|
| ![In the boat, facing the serpent](docs/images/serpent-vita.jpg) | ![Jade in the cave](docs/images/cave-vita.jpg) |
| ![Jade in town](docs/images/town-vita.jpg) | ![In the boat, at night](docs/images/boat-vita.jpg) |
| ![Jade](docs/images/jade-vita.jpg) | ![The Beluga in space](docs/images/space.jpg) |

*These pictures were taken on a real Vita, except the two of the Beluga, which come from an emulator on PC with the same program and the same files. The ones of the town and of the boat at night are from an older version, before the Vita buttons; the numbers at the top are PSVshell's.*

## What it offers

- The whole game, played to the end on a real Vita.
- The Vita's native resolution, 960x544.
- **60 pictures per second on screen** in most places: the game computes 30, and the port draws one more between each pair. It can be turned off with a touch.
- The Vita's own buttons in the game's texts and panels.
- A **Picture** line in the options (*Image* in French): the black bands of 2003, a zoom that fills the screen, or the full picture.
- The game's voices, music and movies. Tried in English and in French.

## Installation

### 1. Prepare the console

You need a modified Vita or PS TV (HENkaku / Ensō, see [vita.hacks.guide](https://vita.hacks.guide)), with about **2.4 GB free** on the memory card.

**Allow unsafe homebrew**: in the Vita's **Settings** app, open **HENkaku Settings** and tick **Enable Unsafe Homebrew**. Without it the game does not start.

No other plugin is needed to start the game. Two are recommended, and are the ones it was played and measured with:

- [CapUnlocker](https://github.com/GrapheneCt/CapUnlocker), which opens the fourth core to games;
- [PSVshell](https://github.com/Electry/PSVshell), which can raise the CPU to 500 MHz.

---

### 2. Get the files

| | |
|---|---|
| The game | *Beyond Good & Evil*, [GOG version](https://www.gog.com/game/beyond_good_and_evil), installed on your PC. It is the only version tried; the 20th Anniversary Edition will not do. |
| irisEng | `irisEng-windows-release-x64-0.2.3.zip`, from [its page](https://github.com/ka87/irisEng/releases/tag/version_0_2_3). It holds the game's scripts, which the next step compiles. |

---

### 3. Prepare the files for the Vita (Windows PC)

A small program puts everything in the right place. It does not change your game and downloads nothing. You need **4 GB free** on the PC.

#### A. Download this repository

Green **Code** button at the top of the page, then **Download ZIP**. Right-click the ZIP, then **Extract All**, in a short place such as `C:\Games\bge`.

#### B. Put the irisEng zip in the `game` folder

Leave it zipped:

```
beyond-good-evil-vita-main/
├── game/        <- the irisEng zip goes here
├── tools/
├── README.md
└── ...
```

#### C. Open PowerShell in `beyond-good-evil-vita-main`

Click in the **address bar** at the top of the window, type only the word `powershell`, then press **Enter**.

#### D. Paste the command

Copy this line, paste it **in that window** (right-click, or Ctrl + V), then press **Enter**:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\prepare.ps1
```

The window goes through five steps, from `1/5` to `5/5`. When you see `Done`, the folder `for-the-vita` opens by itself. In it is the **`bgevita`** folder: that is the one to copy to the Vita.

#### If it does not work

| What you see | What to do |
|---|---|
| `The game was not found` | Add its folder at the end of the command: `-Game "D:\Games\Beyond Good and Evil"` |
| `There is no irisEng-windows-release zip` | See B. |
| `This is not the version this port was made for` | It is not the GOG version of 2003, see step 2. |
| `Not enough free space` | Free some, or add `-Out "E:\bge"` to write on another drive. |
| The window closes at once | Do not double-click `prepare.ps1`: open PowerShell first (C), then paste the command (D). |

---

### 4. Copy to the Vita

#### A. Copy the game files

With VitaShell (USB or FTP), copy the folder `bgevita` (from `for-the-vita`) to `ux0:data/`. You must have:

```
ux0:data/bgevita/
├── sally_clean.bf
├── jade.spe
├── engine.ini
├── vita.cfg
├── BGEMakingOf.bik   (optional: the "Making of" bonus)
└── data/
    ├── scripts.pak
    └── fonts/
```

#### B. Install the port

Copy `BeyondGoodEvil.vpk` (from this repository's **Releases** page) to the console and install it with VitaShell.

## Controls

The game shows the Vita's buttons itself. What changes from a console pad:

| On the Vita | Stands for |
|---|---|
| **R** | R2: run, and the throttle of the vehicles |
| **Touch, left half of the screen** | R1: choose an item |
| **Touch, right half** | R3: the view |
| **Touch, top middle** | turns the 60 pictures per second on or off |

On the map, **R** changes the zoom.

![The map on a real Vita, in French](docs/images/map-vita.jpg)

## Performance

![Guards in the mist, on a real Vita](docs/images/guards-vita.jpg)

*On a real Vita. The number at the top left is the pictures shown per second: 30 here, in one of the heaviest rooms.*

Measured while playing on a real Vita, CPU at 500 MHz with CapUnlocker:

- a game of two hours: 29 to 30 computed pictures per second, 60 on screen, almost everywhere;
- thick mist and some large effects: 30 on screen instead of 60, and lower for a moment in the worst rooms;
- the first boss: 25 to 30 computed.

At 444 MHz, the port's own setting, the game is less smooth; this has not been measured with the current version.

## Known limits

- The picture added in between is a guess: an effect that changes at once can be wrong for a sixtieth of a second.
- The buttons cannot be changed in the game.
- Not checked: PS TV, standby and resume, very long sessions, catching every pearl and animal on the Vita.

## Troubleshooting

| What you see | What to check |
|---|---|
| The game refuses to start | "Enable Unsafe Homebrew" is ticked in HENkaku Settings (step 1) |
| The game closes at once | `sally_clean.bf` and `jade.spe` are in `ux0:data/bgevita/` and were copied whole |
| It stays black after the start | `data/scripts.pak` is there; wait a full minute |
| It is slow | CapUnlocker is installed; try 500 MHz with PSVshell |

To report a problem, attach `ux0:data/bgevita/user/debug.log` and `affichage.log`, copied **before** starting the game again: each start replaces them.

**Save files:** `ux0:data/bgevita/user/` (`sally.idx` and `slot0.sav` to `slot4.sav`). Copy them together before an update. Installing a new version does not erase them.

## Building

Under WSL (Ubuntu) or Linux, with [VitaSDK](https://vitasdk.org) (SDL3, FreeType, libpng, zlib) and a recent clang:

```bash
export VITASDK=/usr/local/vitasdk
bash vita/vita/video/ffmpeg.sh ffmpeg-9.1.tar.xz   # once: FFmpeg with Bink alone
bash build.sh
```

Result: `build/BeyondGoodEvil.vpk`.

| Folder | Contents |
|---|---|
| `vita/` | irisEng, changed for the Vita (`vita/vita/`: what is new) |
| `port/` | the display layer: Direct3D 9 calls turned into GXM, and the pictures in between |
| `tools/` | preparation of the game files |
| `game/` | empty: the place for the irisEng zip |

## Credits

- **Michel Ancel** and **Ubisoft**, for the game.
- **ka87**, for [IRIS Engine](https://github.com/ka87/irisEng), without which this port would not exist.
- **NDRWhun** and the **NFSCVita contributors**, for [UG1VITA](https://github.com/NDRWhun/UG1VITA) and the display layer this one starts from; other parts are listed in [THIRD_PARTY.md](port/THIRD_PARTY.md).
- The teams of [FFmpeg](https://ffmpeg.org), [SDL](https://libsdl.org), [FreeType](https://freetype.org) and **VitaSDK**.

## License

IRIS Engine and this port are under the **GNU General Public License, version 3**, see [LICENSE](LICENSE). The display layer in `port/` keeps its MIT license, and the libraries their own.

Beyond Good & Evil, its name, logo and pictures belong to Ubisoft. This is a fan project, not linked to Ubisoft or Sony, and not commercial.
