# WiiU USB Loader for Stroopwafel

> [!WARNING]
> **Proof of concept: use at your own risk.** Provided as-is, without warranty of any kind (see [LICENSE](LICENSE)),
> and **no support is provided**. It patches the console's system software while it runs, so it can crash games or
> the console, or cause data loss. Make backups.
>
> **AI disclosure:** the code was written by an AI (Anthropic's Claude), except the files named under [Credits](#credits).

Run Wii U games, with their updates and DLC, from a **FAT32 or NTFS USB drive**. It's one file, a plugin for
[Stroopwafel](https://github.com/StroopwafelCFW/stroopwafel), and the loader appears on the Wii U Menu by itself.

- Games are plain folders on the drive (Loadiine style) or `.wua` files (Cemu's compressed archive format), read directly
  without unpacking them first.
- Updates and DLC are used automatically, without installing them.
- List view, or cover view with box and disc art, and a search by name. Works with the GamePad's buttons and touch screen.
- Shortcuts on the Wii U Menu that start a game directly.
- Saves go to the SD card, apart from installed copies of the same game. A game's folder and `.wua` copies share one save.

No Stroopwafel? Use the [version for Aroma only](https://github.com/sw684/WiiU-USB-Loader), v0.11.0.

**Contents:** [Requirements](#requirements) · [Install](#install) · [FAT32 or NTFS](#fat32-or-ntfs) ·
[Games on the USB drive](#games-on-the-usb-drive) · [Usage](#usage) · [Cover art](#cover-art) ·
[Files on the SD card](#files-on-the-sd-card) · [How it works](#how-it-works) · [Build](#build) · [Credits](#credits)

## Requirements

- A Wii U with **ISFShax** and **Stroopwafel**, and an up-to-date **Aroma** (firmware 5.5.x), all installed and working. Installing
  ISFShax changes the console's system storage: follow its own guide. The loader doesn't install or change any of them.
- A USB drive formatted **FAT32** or **NTFS** (not exFAT) with an **MBR** partition table. For FAT32, drives over 32 GB need a tool
  such as *guiformat*. Up to 2 TB with 512-byte sectors, 16 TB with 4K sectors (detected automatically).
- **Daily Log** (a built-in system app): games run in its place, so don't delete it.
- Your own game dumps (`code` / `content` / `meta`), and optionally their update and DLC, or your own `.wua` files.

## Install

1. Copy `5usbldr.ipx` from the [latest release](https://github.com/sw684/WiiU-USB-Loader-Stroopwafel/releases) to `sd:/wiiu/ios_plugins/`
   (or `/storage_slc/sys/hax/ios_plugins`), wherever your other Stroopwafel plugins are.
2. If you used the version for Aroma only, delete `sd:/wiiu/environments/aroma/plugins/WiiUUSBLoader.wps` and
   `sd:/wiiu/apps/WiiUUSBLoader.wuhb`, or you'll see two icons. Your saves, cover art and settings are kept.
3. Power the console fully off and on. *WiiU USB Loader* is on the Wii U Menu.

**To update,** replace the file. **To remove the loader,** delete it. Power the console fully off and on after either.

Don't move or delete the loader in the console's Data Management.

## FAT32 or NTFS

Both work. The loader doesn't create or change any files on an NTFS drive. Compared with FAT32:

- `.wua` files of 4 GiB and more work as they are, without splitting them.
- A `.wua` game's code is unpacked to free space on the drive, without making a file of it. That space stays free for
  Windows, but deleted files can't be recovered from it anymore. If the drive wasn't removed safely from Windows, needs a
  check, or is too full, the SD card is used instead.
- Turn off Windows' *Compress this drive* and *Encrypt contents* for the games: such files can't be read, and the loader
  greys out a game when it notices.
- Use *Safely Remove* in Windows before you unplug the drive, or recent changes may be missing on the console.

## Games on the USB drive

```
usb:/wiiu/games/
    Mario Kart 8 [AMKE01]/   any name, up to 254 characters
        code/  content/  meta/
        update/              (optional) title id 0005000E...
            code/  content/  meta/
        dlc/                 (optional) title id 0005000C...
            code/  content/  meta/
    Captain Toad.wua         a .wua file: as it is (on FAT32, if it's under 4 GiB)
    Breath of the Wild.wua/  a bigger one on FAT32: a folder named like the file, holding chunks
        00  01  02  03
```

A folder's update and DLC must belong to the same game (same last 8 digits of the title id), or the game is greyed out with the
reason. Don't end a normal game folder's name in `.wua`: the loader would take it for a split one.

### .wua files

A WUA holds the base game and, if you added them in Cemu, its update and DLC; all are used automatically.

FAT32 can't hold files of 4 GiB or more, so for a FAT32 drive bigger ones are split into chunks. Two tools do that (open one and use
GitHub's download button):

- [`split-wua.py`](tools/split-wua.py) (Python 3.6+) copies and splits them:
  `python split-wua.py "Breath of the Wild.wua" E:\`
- [`split-wua-drop.bat`](tools/split-wua-drop.bat) for Windows needs nothing installed: drop
  `.wua` files on it. The result goes to `split_wua` next to it; copy what's in there to `wiiu/games/` on the USB drive.

## Usage

Open *WiiU USB Loader* on the Wii U Menu, pick a game and press **A**.

| Button | |
|---|---|
| **A** | start the game |
| **X** | [search](#searching) for a game |
| **Y** | add the game to the Wii U Menu, or remove it |
| **-** | switch between the list and the cover view |
| **+** | settings |

In the cover view, hold left or right to scroll quickly.

### Searching

Press **X** and type part of the name, with the buttons or the touch screen. The results change with each letter; choose one to go
to that game in the list or cover view. Accents and signs don't matter: `pokemon` finds *Pokémon*, and `pacman` finds *PAC-MAN*.

### Settings

| | |
|---|---|
| **USB drive** | [choose the USB drive](#choosing-the-usb-drive) or partition |
| **Search for USB drives** | after connecting or swapping a drive |
| **Read all games again** | without using the [saved list](#the-games-list) |
| **Download cover art** | the [box and disc art](#cover-art) of all games at once |

A folder game's code is read straight from the drive. A `.wua` game's code is unpacked to the USB drive on every launch, which can take
a few seconds on a slow stick; don't unplug the drive meanwhile. On FAT32 it goes to `usb:/wiiu/usbloader/cache/`, which is emptied on
the next launch.

### The games list

The first time the loader reads a drive it opens every game, which can take a while with many `.wua` files. It keeps what it found on
the SD card, so after that only new or changed files are opened. Games you add, remove or replace show up by themselves. If the list
ever looks wrong, press **+** and choose *Read all games again*.

### Choosing the USB drive

With several USB drives or partitions, press **+** and choose *USB drive* to see them all and pick the one to read games from. The choice is remembered, also
if you move the drive to another USB port. If that drive isn't connected, the loader says so instead of using another one.

**Automatic** (the default) uses the first FAT32 or NTFS partition that has a `wiiu/games` folder. Use *Search for USB drives*
after connecting a drive.

The Wii U Menu doesn't like two USB drives being connected at once. Either connect the second one while the loader is open and unplug it
before you go back to the menu, or swap drives and leave the setting on **Automatic**. Never unplug a drive while a game is running
from it.

### Wii U Menu shortcuts

Shortcuts are files in `sd:/wiiu/apps/WiiUUSBLoader/`: if a game is no longer on the drive, delete its file there. A shortcut looks for
its game on the drive chosen in the loader.

Shortcuts made with v0.11.0 or earlier don't work with this version: remove them and add them again.

## Cover art

Box and disc art is downloaded once from [GameTDB](https://www.gametdb.com/) and kept on the SD card, so it also works offline
afterwards. You can add your own in the same two folders:

```
sd:/wiiu/usbloader/art/
    covers/AKBE01.jpg    the full wrap (back, spine and front in one wide image) or only the front
    discs/AKBE01.png     the disc
```

To get all of it at once, press **+** and choose *Download cover art*. That screen shows how much is missing and downloads it with a
progress bar, covers first, then discs. You can stop it and go on another time.

- Name each image with the game's ID, which is shown under the game in the cover view. `.jpg` and `.png` both work.
- To replace an image, delete the old one and add yours. The loader never overwrites or deletes art that's there.
- `.none` files mark art that GameTDB doesn't have. Your own image is used anyway; delete the file to search again, or press **X** on the download screen to
  search again for all of them.
- A game's folder and `.wua` copies share the same art.

**Without internet on the console:** download the *Covers* (`coverM`) and *Original Discs* (`discM`) zips for your region from
[GameTDB's Wii U downloads](https://www.gametdb.com/WiiU/Downloads). Open them and copy the images themselves, not their folders, into
`covers/` and `discs/`; there's nothing to rename. The zips only have front covers.

## Files on the SD card

Besides `5usbldr.ipx` and shortcuts, everything is in `sd:/wiiu/usbloader/`:

| | |
|---|---|
| `saves/<title id>/` | your saves: **back these up** |
| `art/` | cover art, downloaded again if you delete it |
| `settings.txt` | list or cover view, and the chosen USB drive; made when you change one of them |
| `games-<number>.bin` | the saved games list, one per USB drive; made again if you delete it |
| `cache/` | a game's code, only if it can't be read from the USB drive; emptied on the next launch |

Up to v0.12.0 a folder with a different ID in its name, like `Game [ARKE01]`, had its own save in `saves/ARKE01/`. To go on
with it, rename that folder to the game's title ID (`title_id` in its `meta/meta.xml`). If there's a folder with that name
already, from the `.wua` copy, move it away first.

## How it works

1. **When the console starts,** Stroopwafel loads the plugin into the system software (IOSU). The plugin writes the loader to the system's
   RAM drive, and the Wii U Menu lists it like an installed title. That makes the start about a second longer. Nothing is installed in
   the console's storage, and it's all gone when the console is turned off.
2. **When you start a game,** the loader tells the plugin where the game's code is on the USB drive, and starts Daily Log. The plugin gives
   the system the game's code instead, with the game's own memory settings.
3. **While the game runs,** an Aroma plugin, also packed inside, sends its file reads to the USB drive, its DLC checks to the DLC there,
   and its saves to the SD card. It does nothing in other games and apps.

More detail for developers is in [INTERNALS.md](INTERNALS.md).

## Build

The file is built from three repositories:

| Part | Source |
|---|---|
| Stroopwafel plugin | this repository |
| App | [WiiU-USB-Loader, branch `stroopwafel`](https://github.com/sw684/WiiU-USB-Loader/tree/stroopwafel) |
| Aroma plugin | [WiiU-USB-Loader-Plugin, branch `stroopwafel`](https://github.com/sw684/WiiU-USB-Loader-Plugin/tree/stroopwafel) |

Install what the [app](https://github.com/sw684/WiiU-USB-Loader/blob/stroopwafel/README.md#building) and the
[Aroma plugin](https://github.com/sw684/WiiU-USB-Loader-Plugin/blob/stroopwafel/README.md#building) need, devkitARM
(`pacman -S --needed devkitARM`) and Python 3. Then:

```
git clone https://github.com/StroopwafelCFW/stroopwafel.git
git clone https://github.com/sw684/WiiU-USB-Loader-Stroopwafel.git wafel
git clone -b stroopwafel https://github.com/sw684/WiiU-USB-Loader.git launcher
git clone -b stroopwafel https://github.com/sw684/WiiU-USB-Loader-Plugin.git plugin
make -C launcher
make -C plugin
python3 launcher/tools/make-title.py launcher/WiiUUSBLoader.rpx launcher/icon.png title launcher/title.pack
export STROOPWAFEL_ROOT=$PWD/stroopwafel
make -C wafel
```

This produces `wafel/5usbldr.ipx`. Use the same version of all three: `USBLDR_RELEASE` in `source/protocol.h`, `APP_VERSION` in the app
and `WUPS_PLUGIN_VERSION` in the Aroma plugin.

This is an unsupported proof of concept, so developers are welcome to take it and make their own versions.

## Credits

[Stroopwafel](https://github.com/StroopwafelCFW/stroopwafel) by shinyquagsire23, jan-hofmeier and contributors. It loads this plugin
and provides the hooks it's built on. The build files `crt0.S`, `ccd00.ld`, `ccd00.specs`, `elf_rules` and `Makefile` come from its
example plugin, some with changes.

- [Aroma](https://github.com/wiiu-env) (MochaPayload, ContentRedirectionModule, libmocha, and the start screen of
  [homebrew_on_menu_plugin](https://github.com/wiiu-env/homebrew_on_menu_plugin)): Maschell and contributors
- Loadiine: dimok and contributors
- libfat: Michael "Chishm" Chisholm and contributors
- Cover view and Wii U Menu shortcuts: [Ploggy](https://github.com/Ploggy). The shortcut code is adapted from
  [Maelle](https://github.com/michyprima/Maelle) by michyprima (GPLv3)
- Box and disc art: [GameTDB](https://www.gametdb.com/)

## License

GPL-3.0, see [LICENSE](LICENSE), except the files from Stroopwafel named above.
