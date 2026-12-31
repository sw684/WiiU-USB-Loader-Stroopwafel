# How the Stroopwafel plugin works inside

For developers. The app and the Aroma plugin have their own notes, in the `CLAUDE.md` of their repositories'
`stroopwafel` branches.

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

A game's program is given to the system under its own name, followed by the arguments from its `cos.xml`: some games look at them.
When a game starts itself again, the Aroma plugin sends the new arguments first (`IPC_USBLDR_RELAUNCH`). They replace the ones from
`cos.xml`, and the plugin serves the same game, with its launch note, to the next start of Daily Log.

## Test on the PC

`test/run.sh` runs the plugin on the PC against MCP's real code, in a small ARM interpreter. It needs a memory dump of your
own console (256 KiB from 0x05000000), which isn't included.
