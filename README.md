# WiiU USB Loader: Stroopwafel plugin

> [!WARNING]
> **Proof of concept: use at your own risk.** Provided as-is, without warranty of any kind (see [LICENSE](LICENSE)),
> and **no support is provided**. It patches the console's system software while it runs, so it can crash games or
> the console, or cause data loss. Make backups.
>
> **AI disclosure:** the code was written by an AI (Anthropic's Claude), except the files named under [Credits](#credits).

The part of [WiiU USB Loader](https://github.com/sw684/WiiU-USB-Loader) that runs in IOSU, as a plugin for [Stroopwafel](https://github.com/StroopwafelCFW/stroopwafel).
With it the app no longer puts code next to Mocha. The Aroma plugin (`WiiUUSBLoader.wps`) is packed inside: the app fetches it
from here and hands it to Aroma when a game is launched, so it doesn't have to be installed. The app is packed inside too: when
the console starts, the plugin writes it to the system's RAM drive and the Wii U Menu lists it. Nothing of it is on the SD card
or in the console's storage, and it's gone when the console is turned off. Aroma is still needed.

It only has an effect with Stroopwafel, which needs ISFShax. Without this plugin the app works as before.

## Install

Copy `5usbldr.ipx` to `sd:/wiiu/ios_plugins/` (or `/storage_slc/sys/hax/ios_plugins`, wherever your other plugins are), then turn the
console off and on. To remove it, delete the file and turn the console off and on. Don't move or delete the title in the console's Data
Management.

Writing the title makes the console's start about a second longer.

## Build

Use the app and the Aroma plugin of the same version: `USBLDR_RELEASE` in `source/protocol.h`, `APP_VERSION` and
`WUPS_PLUGIN_VERSION`. It needs devkitARM, Python 3 and Stroopwafel's sources.

```
export STROOPWAFEL_ROOT=/path/to/stroopwafel
python launcher/tools/make-title.py WiiUUSBLoader.rpx icon.png out title.pack   # the app's files; TITLE_PACK=..., default: ../launcher/title.pack
make AROMA_PLUGIN=/path/to/WiiUUSBLoader.wps   # default: ../plugin/WiiUUSBLoader.wps
```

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
