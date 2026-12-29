# WiiU USB Loader: Stroopwafel plugin

> [!WARNING]
> **Proof of concept: use at your own risk.** Provided as-is, without warranty of any kind (see [LICENSE](LICENSE)),
> and **no support is provided**. It patches the console's system software while it runs, so it can crash games or
> the console, or cause data loss. Make backups.
>
> **AI disclosure:** the code was written by an AI (Anthropic's Claude), except the files named under [Credits](#credits).

Run Wii U games, with their updates and DLC, from a **FAT32 or NTFS USB drive**. This is
[WiiU USB Loader](https://github.com/sw684/WiiU-USB-Loader) as one file, a plugin for
[Stroopwafel](https://github.com/StroopwafelCFW/stroopwafel).

The app and its Aroma plugin are packed inside. When the console starts, the app is written to the system's RAM drive and the Wii U
Menu lists it. None of it is installed on the SD card or in the console's storage, and it's gone when the console is turned off.

No Stroopwafel? Use the [version for Aroma only](https://github.com/sw684/WiiU-USB-Loader).

## Install

You need **Aroma** (it does part of the work while a game runs), **ISFShax** and **Stroopwafel**, all installed and working. Installing
ISFShax changes the console's system storage: follow its own guide.

1. Copy `5usbldr.ipx` from the [latest release](https://github.com/sw684/WiiU-USB-Loader-Stroopwafel/releases) to `sd:/wiiu/ios_plugins/`
   (or `/storage_slc/sys/hax/ios_plugins`), wherever your other plugins are.
2. If you used the version for Aroma only, delete `sd:/wiiu/environments/aroma/plugins/WiiUUSBLoader.wps` and
   `sd:/wiiu/apps/WiiUUSBLoader.wuhb`. Your saves, cover art and settings are kept.
3. Power the console fully off and on. *WiiU USB Loader* is on the Wii U Menu.

To update, replace the file. To remove the loader, delete it. Power the console fully off and on after either. Don't move or delete the
title in the console's Data Management.

How to prepare the USB drive, use the app and add cover art is in the
[app's README](https://github.com/sw684/WiiU-USB-Loader/blob/stroopwafel/README.md#fat32-or-ntfs).

Writing the title makes the console's start about a second longer.

## Build

You need what the [app](https://github.com/sw684/WiiU-USB-Loader/blob/stroopwafel/README.md#building) and the
[Aroma plugin](https://github.com/sw684/WiiU-USB-Loader-Plugin/blob/stroopwafel/README.md#building) need, devkitARM (`pacman -S --needed devkitARM`) and Python 3.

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

`test/run.sh` runs the plugin on the PC against MCP's real code, in a small ARM interpreter. It needs a memory dump of your
own console (256 KiB from 0x05000000), which isn't included.

## How it works

Two calls in MCP are replaced through Stroopwafel's trampolines, both in places that Mocha doesn't touch:

| Address | What it is | Used for |
|---|---|---|
| `0x0501ccf6` | LoadFile looks up the app that asks for a file in its code folder | giving Daily Log the game's `.rpx` and `.rpl` files |
| `0x0501de6a` | last call of the title preparation | the game's memory layout, permissions and SDK version |

For the title on the RAM drive, an unused entry of MCP's table of title folders is changed, and five calls are replaced: the title's
version (`0x050244ce`) and its ticket (`0x0501d9b4`, `0x0501dce6`, `0x0501eb2c`, `0x05023ee0`). They only answer for the loader's own
title ID. The files are written in that entry's mount function, before MCP looks for titles.

They go to `/vol/storage_ramdisk01/sys/cache/a/00050000/55534c44`. MCP gives nearly all of the RAM drive to its own folders, and
its cache of program files is the one with room: 100 MB, of which 30 were used with the menu running. The path is short because
53 characters are the most that work: with 54, the system doesn't find the title's settings and its start takes 30 seconds longer.

minute reads at most 4 MiB of a plugin; the build stops if the file is larger.

The app sends its commands to `/dev/usbldr` (`source/protocol.h`). On a system where those calls aren't as expected, the plugin
changes nothing and the device doesn't exist.

## Credits

[Stroopwafel](https://github.com/StroopwafelCFW/stroopwafel) by shinyquagsire23, jan-hofmeier and contributors. It loads this plugin
and provides the hooks it's built on. The build files `crt0.S`, `ccd00.ld`, `ccd00.specs`, `elf_rules` and `Makefile` come from its
example plugin, some with changes.

## License

GPL-3.0, see [LICENSE](LICENSE), except the files from Stroopwafel named above.
