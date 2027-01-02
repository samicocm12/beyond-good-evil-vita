# Beyond Good & Evil – PS Vita

*[Version française](README.fr.md)*

![Jade and Pey'j](docs/images/cover.jpg)

A port of **Beyond Good & Evil** (2003) to the PS Vita. It is built on [IRIS Engine (irisEng)](https://github.com/ka87/irisEng) by ka87, an open-source reimplementation of the game's engine: that engine was brought to the console, with a display layer written for the Vita's graphics chip.

> **The game files are not included.** You need your own copy of the game, the **GOG version**.

| | |
|---|---|
| ![In the boat, facing the serpent](docs/images/serpent-vita.jpg) | ![Jade in the cave](docs/images/cave-vita.jpg) |
| ![Jade in town](docs/images/town-vita.jpg) | ![Jade facing the sun](docs/images/sunrise-vita.jpg) |
| ![Jade](docs/images/jade-vita.jpg) | ![The Beluga in space](docs/images/space.jpg) |

*These pictures were taken on a real Vita.*

## What it offers

- The whole game, played to the end on a real Vita.
- The Vita's native resolution, 960x544.
- **60 pictures per second on screen** in most places: the game computes 30, and the port draws one more between each pair. It can be turned off with a touch.
- The Vita's own buttons in the game's texts and panels.
- A new **Picture** setting in the game's options: the black bands of 2003, a zoom that fills the screen, or the full picture.
- The game's voices, music and movies. Tried in English and in French.

## Installation

You need:

- a modified Vita or PS TV (HENkaku / Ensō, see [vita.hacks.guide](https://vita.hacks.guide)) with VitaShell and **2.4 GB free** on the memory card;
- the plugin [CapUnlocker](https://github.com/GrapheneCt/CapUnlocker): **you need it to get the same performance**. It opens the fourth core of the Vita to games;
- *Beyond Good & Evil*, [GOG version of 2003](https://www.gog.com/game/beyond_good_and_evil), installed on a Windows 10 or 11 PC. The 20th Anniversary Edition will not do.

### 1. Prepare the Vita

Once only: **Settings**, **HENkaku Settings**, tick **Enable Unsafe Homebrew**. Without it the game does not start.

Then open **VitaShell** and choose how the files will travel. **SELECT** starts either USB or FTP; to change which, press **START** in VitaShell and look for **SELECT button**.

- **By USB cable**: plug the Vita into the PC, press **SELECT**.
- **By Wi-Fi**: the Vita and the PC on the same network, press **SELECT**. VitaShell shows an address such as `192.168.1.20:1337`: note it.

Leave VitaShell on that screen until the end of the copy.

### 2. Run the program on the PC

1. Download **both files** from the **Releases** page, **`BeyondGoodEvil-Vita-Installer.exe`** and **`BeyondGoodEvil.vpk`**, into the same folder. Then open the installer: it finds the VPK beside it.
2. **Your game**: the folder is normally found by itself. If not, click the button beside it and choose the one that contains `sally_clean.bf`.
3. **Your Vita**: by USB, the program says "Vita found". By Wi-Fi, choose the second line and type the address shown by VitaShell.
4. Click **Install** and wait for the message "Almost done".

![The window of the program](docs/images/installer-en.png)

The window is in French on a French Windows, in English everywhere else. The program changes nothing in your game. All it downloads is [irisEng](https://github.com/ka87/irisEng/releases/tag/version_0_2_3) (138 MB), from its official page. It needs 1.5 GB free on the PC while it works.

Windows may say "Windows protected your PC", because the program is not signed: **More info**, then **Run anyway**. Its code is in [`tools/installer`](tools/installer/Installer.cs).

A few antivirus programs may flag it: 3 out of 70 [on VirusTotal](https://www.virustotal.com/gui/file/90cea2ccfca4f5b109e8680530fbbdc42233f52f26a1bf0e261d0fb5dc39582b) on 2 January 2027, with generic names and no known malware. We believe these are false alarms: the program is new, not signed, downloads irisEng and copies files over the network. SHA-256 of the installer: `90cea2ccfca4f5b109e8680530fbbdc42233f52f26a1bf0e261d0fb5dc39582b`. If you would rather not run it, follow the steps without the installer, below.

### 3. Finish on the Vita

1. Leave the USB or FTP screen of VitaShell with **Circle**.
2. Open `ux0:`, then **`BeyondGoodEvil.vpk`**, and accept the installation.
3. Start the game from its bubble.

### Updating

Do the same with the two new files. The installer copies only what is missing or has changed, and keeps your saves and your settings. Then install `BeyondGoodEvil.vpk` again with VitaShell.

### No Vita at hand?

Choose **Later**: the program puts everything in a folder of the PC. **Choose a folder other than the one that holds the installer and the VPK**, otherwise it stops and says that the VPK is in use. Copy its `bgevita` folder to `ux0:data/` and install the VPK when you can.

**You need [CapUnlocker](https://github.com/GrapheneCt/CapUnlocker)** to get the performance described here: it opens the fourth core of the Vita to games. Without it the game starts, but runs slower. [PSVshell](https://github.com/Electry/PSVshell) is optional: it can raise the CPU to 500 MHz.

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

## Known limits

- Thick mist, some large effects and the first boss are slower: about 27 to 29 computed pictures per second at the boss, less in its heaviest moments, instead of 30.
- The picture added in between is a guess: an effect that changes at once can be wrong for a sixtieth of a second.
- The buttons cannot be changed in the game.
- Not checked: PS TV, standby and resume, very long sessions, catching every pearl and animal on the Vita.

## Troubleshooting

| What you see | What to check |
|---|---|
| "Waiting for the Vita" | VitaShell is on its USB screen, and the cable carries data, not only power; or use Wi-Fi |
| "The Vita does not answer" | The FTP screen of VitaShell is open, the address is the one it shows, both are on the same network |
| "This is not the right version of the game" | It must be the GOG version of 2003, not the 20th Anniversary Edition |
| The VPK is in use by another process | With **Later**, choose a folder other than the one that holds the installer and the VPK |
| The copy stopped | Click **Install** again: what was copied whole is not copied again |
| The game refuses to start | "Enable Unsafe Homebrew" is ticked in HENkaku Settings |
| The game closes at once | `sally_clean.bf` and `jade.spe` are in `ux0:data/bgevita/` and were copied whole |
| It stays black after the start | `data/scripts.pak` is there; wait a full minute |
| It is slow | You need CapUnlocker: check that it is installed; then try 500 MHz with PSVshell |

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
