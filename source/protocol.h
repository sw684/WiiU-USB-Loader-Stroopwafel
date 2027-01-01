// The protocol between the app and this plugin. The structures are the same as in the app's source/ios_patch.h: change both.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define USBLDR_DEVICE "/dev/usbldr"
#define USBLDR_RELEASE "v0.12.3" // keep in step with the app and the Aroma plugin that are packed in

// ioctl 100 on that device; the first word is the command (the same as for the version that goes through Mocha)
#define IPC_CUSTOM_USBLDR_SET_CODE_DIR 0xE0
#define IPC_CUSTOM_USBLDR_SET_CODE_MAP 0xE1
#define IPC_USBLDR_PATCH_VERSION       0xE2 // reply: magic, version, size and checksum of the packed Aroma plugin
#define IPC_USBLDR_GET_AROMA_PLUGIN    0xE3 // then the offset; replies with that part and returns its length
// The app's note about the game it starts, for the Aroma plugin in the game's process: the text of pending.txt (launchGame).
// It's kept in memory until it's asked for, once.
#define IPC_USBLDR_SET_LAUNCH  0xE4 // then the text; without text there's no note anymore
#define IPC_USBLDR_TAKE_LAUNCH 0xE5 // replies with the text and returns its length, 0 if there's none
#define USBLDR_LAUNCH_MAX      1024
// The game is about to start itself again (SYSRelaunchTitle): the next Daily Log start is this game once more, with its note.
// Then the text of its new arguments, in place of cos.xml's
#define IPC_USBLDR_RELAUNCH 0xE6
#define USBLDR_IOCTL                   100
#define USBLDR_WAFEL_MAGIC             0x55534C57 // "USLW"
#define USBLDR_WAFEL_VERSION           2

typedef struct __attribute((packed)) {
    char codeDir[256]; // relative to the SD card's root, or USBLDR_MAP_CODEDIR
    char rpxName[64];  // e.g. "Kinopio.rpx"
} USBLDRCodeDirInfo;

// Sent after USBLDRCodeDirInfo: the game's cos.xml memory values, which the host gets instead of the homebrew boost
// (Donkey Kong and Mario Kart 8 ran out of memory with the boost).
#define USBLDR_COS_MAGIC 0x434F5331 // "COS1"
typedef struct __attribute((packed)) {
    uint32_t magic;
    uint32_t max_size, avail_size, codegen_size, codegen_core, max_codesize, overlay_arena;
    uint32_t num_workarea_heap_blocks, num_codearea_heap_blocks;
    uint32_t default_stack_size[3], default_redzone_size[3], exception_stack_size[3];
    uint32_t sdk_version; // app.xml <sdk_version> (decimal)
} USBLDRCosValues;
// Sent after USBLDRCosValues (which has no magic if there are none): the rest of cos.xml's argstr, after the .rpx, as text.
// Some games need it: Just Dance 4 only loads its game logic with "JD4.BF /cpp /binload/fe". An older plugin ignores it.
#define USBLDR_ARGS_MAX 1024

// Sent before USBLDRCodeDirInfo: where the code files lie on the USB drive, so they are read from there and nothing is
// copied to the SD card. Reply: USBLDR_MAP_MAGIC, then a checksum per file.
#define USBLDR_MAP_MAGIC   0x4D415031 // "MAP1"
#define USBLDR_MAP_CODEDIR "@usb"     // as codeDir: use the map instead of a folder on the SD card
typedef struct __attribute((packed)) {
    uint32_t magic, sectorSize, fileCount, extentCount;
    char device[16]; // "/dev/usb01"
} USBLDRMapHeader; // then fileCount USBLDRMapFile, then extentCount USBLDRMapExtent
typedef struct __attribute((packed)) {
    char name[64];
    uint32_t size, firstExtent, extentCount;
} USBLDRMapFile;
typedef struct __attribute((packed)) {
    uint32_t fileOffset, sector, sectors; // fileOffset in bytes, sector from the start of the drive
} USBLDRMapExtent;
