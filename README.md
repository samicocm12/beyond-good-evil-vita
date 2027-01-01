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

You need:

- a modified Vita or PS TV (HENkaku / Ensō, see [vita.hacks.guide](https://vita.hacks.guide)) with VitaShell and **2.4 GB free** on the memory card;
- *Beyond Good & Evil*, [GOG version of 2003](https://www.gog.com/game/beyond_good_and_evil), installed on a Windows 10 or 11 PC. The 20th Anniversary Edition will not do.

### 1. Prepare the Vita

Once only: **Settings**, **HENkaku Settings**, tick **Enable Unsafe Homebrew**. Without it the game does not start.

Then open **VitaShell** and choose how the files will travel. **SELECT** starts either USB or FTP; to change which, press **START** in VitaShell and look for **SELECT button**.

- **By USB cable**: plug the Vita into the PC, press **SELECT**.
- **By Wi-Fi**: the Vita and the PC on the same network, press **SELECT**. VitaShell shows an address such as `192.168.1.20:1337`: note it.

Leave VitaShell on that screen until the end of the copy.

### 2. Run the program on the PC

1. Download **`BeyondGoodEvil-Vita-Installer.exe`** from the **Releases** page and open it. Nothing else to download: the VPK is inside.
2. **Your game**: the folder is normally found by itself. If not, click the button beside it and choose the one that contains `sally_clean.bf`.
3. **Your Vita**: by USB, the program says "Vita found". By Wi-Fi, choose the second line and type the address shown by VitaShell.
4. Click **Install** and wait for the message "Almost done".

![The window of the program, here in French](docs/images/installer.png)

The window is in French on a French Windows, in English everywhere else. The program changes nothing in your game. All it downloads is [irisEng](https://github.com/ka87/irisEng/releases/tag/version_0_2_3) (138 MB), from its official page. It needs 1.5 GB free on the PC while it works.

Windows may say "Windows protected your PC", because the program is not signed: **More info**, then **Run anyway**. Its code is in [`tools/installer`](tools/installer/Installer.cs).

### 3. Finish on the Vita

1. Leave the USB or FTP screen of VitaShell with **Circle**.
2. Open `ux0:`, then **`BeyondGoodEvil.vpk`**, and accept the installation.
3. Start the game from its bubble.

### Updating

Do the same with the new program. It copies only what is missing or has changed, and keeps your saves and your settings. Then install `BeyondGoodEvil.vpk` again with VitaShell.

### No Vita at hand?

Choose **Later**: the program puts everything in a folder of the PC. Copy its `bgevita` folder to `ux0:data/` and install the VPK when you can.

Two plugins are recommended, not required; the game was played and measured with them: [CapUnlocker](https://github.com/GrapheneCt/CapUnlocker), which opens the fourth core to games, and [PSVshell](https://github.com/Electry/PSVshell), which can raise the CPU to 500 MHz.

<details>
<summary>Without the program, by hand</summary>

Download this repository (**Code**, **Download ZIP**), put `irisEng-windows-release-x64-0.2.3.zip` in its `game` folder, open PowerShell in the repository's folder and run:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\prepare.ps1
```

Add `-Game "D:\Games\Beyond Good and Evil"` if the game is not found. Then copy the folder `for-the-vita\bgevita` to `ux0:data/`, and install `BeyondGoodEvil.vpk` (**Releases** page) with VitaShell.

</details>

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

- Version 1.00: in thick mist, the edges of objects show small steps. A fix is being tried on a real Vita.
- The picture added in between is a guess: an effect that changes at once can be wrong for a sixtieth of a second.
- The buttons cannot be changed in the game.
- Not checked: PS TV, standby and resume, very long sessions, catching every pearl and animal on the Vita.

## Troubleshooting

| What you see | What to check |
|---|---|
| "Waiting for the Vita" | VitaShell is on its USB screen, and the cable carries data, not only power; or use Wi-Fi |
| "The Vita does not answer" | The FTP screen of VitaShell is open, the address is the one it shows, both are on the same network |
| "This is not the right version of the game" | It must be the GOG version of 2003, not the 20th Anniversary Edition |
| The copy stopped | Click **Install** again: what was copied whole is not copied again |
| The game refuses to start | "Enable Unsafe Homebrew" is ticked in HENkaku Settings |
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
| `tools/` | the installer and the preparation of the game files |
| `game/` | empty: the place for the irisEng zip |

## Credits

- **Michel Ancel** and **Ubisoft**, for the game.
- **ka87**, for [IRIS Engine](https://github.com/ka87/irisEng), without which this port would not exist.
- **NDRWhun** and the **NFSCVita contributors**, for [UG1VITA](https://github.com/NDRWhun/UG1VITA) and the display layer this one starts from; other parts are listed in [THIRD_PARTY.md](port/THIRD_PARTY.md).
- The teams of [FFmpeg](https://ffmpeg.org), [SDL](https://libsdl.org), [FreeType](https://freetype.org) and **VitaSDK**.

## License

IRIS Engine and this port are under the **GNU General Public License, version 3**, see [LICENSE](LICENSE). The display layer in `port/` keeps its MIT license, and the libraries their own.

Beyond Good & Evil, its name, logo and pictures belong to Ubisoft. This is a fan project, not linked to Ubisoft or Sony, and not commercial.
