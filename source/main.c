// WiiU USB Loader as a Stroopwafel plugin: the part that runs in IOSU's MCP process (ARM, big endian).
//
// It serves a game's .rpx and .rpl files to the app that hosts it (Daily Log), and gives that app the game's memory layout.
// The loader app says which game through the device /dev/usbldr. Everything else is left alone.
//
// Stroopwafel loads this before IOSU starts, in memory it sets aside for plugins. Mocha comes later, with Aroma, and
// overwrites the calls at 0x050254D6 (LoadFile), 0x05025242 (ioctl 100) and 0x0501dd78 (ReadCOSXml). So nothing is hooked
// there: both hooks are in places that Mocha leaves alone, inside or after the functions it passes on to.
//
// The addresses are those of firmware 5.5.x. kern_main checks the calls before it replaces them.
#include "protocol.h"
#include <stdbool.h>
#include <string.h>
#include <wafel/dynamic.h>
#include <wafel/ios/svc.h>
#include <wafel/ios/thread.h>
#include <wafel/ios_dynamic.h>
#include <wafel/patch.h>
#include <wafel/trampoline.h>
#include <wafel/utils.h>

typedef struct {
    uint8_t unk[0x10];
    uint32_t pos, type, cafe_pid;
    uint8_t unk2[0xC];
    char name[0x40];
} LoadRequest;
enum { LOAD_FILE_PROCESS_CODE = 0 };

typedef struct __attribute__((packed)) {
    uint8_t unk[0x0C];
    uint64_t titleId;
    uint8_t unk2[0x111C - 0x14];
    uint32_t max_size, avail_size, codegen_size, codegen_core, max_codesize, overlay_arena, workarea_blocks, codearea_blocks;
    struct __attribute__((packed)) { uint32_t group; uint64_t mask; } permissions[19];
    uint32_t stack[3], redzone[3], exception_stack[3];
    uint32_t sdkVersion;
} TitleInfo;
_Static_assert(__builtin_offsetof(LoadRequest, name) == 0x28, "LoadRequest");
_Static_assert(__builtin_offsetof(TitleInfo, max_size) == 0x111C && __builtin_offsetof(TitleInfo, permissions) == 0x113C &&
               __builtin_offsetof(TitleInfo, stack) == 0x1220 && __builtin_offsetof(TitleInfo, sdkVersion) == 0x1244, "TitleInfo");

typedef IOSVec Vec;

static struct {
    bool armed, started, served; // set for a game; an app has started since; that app's main file came from here
    bool cosValid;
    USBLDRCodeDirInfo dir;
    USBLDRCosValues cos;
    char args[USBLDR_ARGS_MAX]; // after the .rpx in the start information, or empty
    USBLDRMapHeader *map;
} S;
static int gLock = -1; // S is used by MCP's own threads (the hooks) and by ours (the device)

// ---- system functions

#define HEAP 0xCAFF
#define svcAlloc      iosAlloc
#define svcAllocAlign iosAllocAligned
#define svcFree       iosFree
#define svcOpen(name, mode) iosOpen((char *) (name), mode)
#define svcClose      iosClose
#define svcIoctl      iosIoctl
#define svcIoctlv     iosIoctlv

#define LOG(fmt, ...) ((int (*)(const char *, ...)) 0x0503dcc0)("[usbldr wafel] " fmt "\n", ##__VA_ARGS__)
#define doLoadFile ((int (*)(const char *, const char *, void *, uint32_t, uint32_t, int *, uint32_t)) (0x05017248 + 1))

static uint32_t length(const char *s) {
    uint32_t n = 0;
    while (s[n]) n++;
    return n;
}
static bool startsWith(const char *s, const char *with) {
    while (*with) if (*s++ != *with++) return false;
    return true;
}
static bool endsWith(const char *s, const char *with) {
    uint32_t a = length(s), b = length(with);
    return a >= b && startsWith(s + a - b, with);
}
static uint32_t append(char *out, uint32_t at, uint32_t size, const char *s) {
    while (*s && at + 1 < size) out[at++] = *s++;
    out[at] = 0;
    return at;
}

// ---- /dev/fsa

typedef union {
    uint8_t b[0x828];
    uint32_t w[0x828 / 4];
} Fsa;
#define OUT(f) (&(f)->w[0x520 / 4])

static Fsa *fsaBuf(void) {
    Fsa *f = svcAlloc(HEAP, sizeof(Fsa));
    if (f) memset(f, 0, sizeof *f);
    return f;
}
static int fsaVec(int fd, Fsa *f, uint32_t req, uint32_t nIn, uint32_t nOut, void *data, uint32_t len) {
    Vec *v = (Vec *) &f->b[0x7C0];
    v[0]   = (Vec){f, 0x520, 0};
    v[1]   = (Vec){data, len, 0};
    v[2]   = (Vec){OUT(f), 0x293, 0};
    return svcIoctlv(fd, req, nIn, nOut, v);
}
static void sdMount(const char *at, bool mount) {
    int fd = svcOpen("/dev/fsa", 0);
    if (fd < 0) return;
    Fsa *f = fsaBuf();
    if (f && mount) {
        append((char *) &f->b[4], 0, 0x27F, "/dev/sdcard01");
        append((char *) &f->b[0x284], 0, 0x27F, at);
        f->w[0x504 / 4] = 2;
        fsaVec(fd, f, 0x01, 2, 1, NULL, 0);
    } else if (f) {
        append((char *) &f->b[4], 0, 0x27F, at);
        f->w[0x284 / 4] = 0x80000002;
        svcIoctl(fd, 0x02, f, 0x520, OUT(f), 0x293);
    }
    if (f) svcFree(HEAP, f);
    svcClose(fd);
}
static int rawOpen(int fd, const char *device, int *handle) {
    Fsa *f = fsaBuf();
    if (!f) return -1;
    append((char *) &f->b[4], 0, 0x27F, device);
    int res = svcIoctl(fd, 0x6A, f, 0x520, OUT(f), 0x293);
    *handle = (int) OUT(f)[1];
    svcFree(HEAP, f);
    return res;
}
static void rawClose(int fd, int handle) {
    Fsa *f = fsaBuf();
    if (!f) return;
    f->w[1] = (uint32_t) handle;
    svcIoctl(fd, 0x6D, f, 0x520, OUT(f), 0x293);
    svcFree(HEAP, f);
}
static int rawRead(int fd, void *data, uint32_t size, uint32_t count, uint32_t sector, int handle) {
    Fsa *f = fsaBuf();
    if (!f) return -1;
    f->w[0x0C / 4] = sector;
    f->w[0x10 / 4] = count;
    f->w[0x14 / 4] = size;
    f->w[0x18 / 4] = (uint32_t) handle;
    int res        = fsaVec(fd, f, 0x6B, 1, 2, data, size * count);
    svcFree(HEAP, f);
    return res;
}

// ---- the code map: files read straight from the sectors of the USB drive (FAT32, which IOSU can't mount there)

static void mapFree(void) {
    if (S.map) svcFree(HEAP, S.map);
    S.map = NULL;
}
static char lower(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

// FAT32 names don't distinguish upper and lower case
static const USBLDRMapFile *mapFind(const char *name) {
    const USBLDRMapFile *f = (const USBLDRMapFile *) (S.map + 1);
    for (uint32_t i = 0; i < S.map->fileCount; i++) {
        uint32_t k = 0;
        while (k < sizeof f[i].name && f[i].name[k] && lower(f[i].name[k]) == lower(name[k])) k++;
        if (k < sizeof f[i].name && !f[i].name[k] && !name[k]) return &f[i];
    }
    return NULL;
}

// Reads up to len bytes at pos (both multiples of the sector size) with the drive already open. Whole sectors are read, so
// bytes after the end of the file may be written to out, never past len. Returns the bytes of the file read.
static int mapRead(int fsa, int dev, const USBLDRMapFile *f, uint32_t pos, uint8_t *out, uint32_t len) {
    const USBLDRMapExtent *e = (const USBLDRMapExtent *) ((const USBLDRMapFile *) (S.map + 1) + S.map->fileCount) + f->firstExtent;
    uint32_t shift = 9;
    while ((1u << shift) < S.map->sectorSize) shift++;
    if (pos >= f->size) return 0;
    if ((pos | len) & ((1u << shift) - 1)) return -1;
    uint32_t want = f->size - pos < len ? f->size - pos : len, i = 0;
    for (uint32_t done = 0; done < want;) {
        uint32_t sector = (pos + done) >> shift;
        while (i < f->extentCount && sector >= (e[i].fileOffset >> shift) + e[i].sectors) i++;
        if (i == f->extentCount || sector < e[i].fileOffset >> shift) return -1;
        uint32_t skip  = sector - (e[i].fileOffset >> shift);
        uint32_t count = (want - done + (1u << shift) - 1) >> shift;
        if (count > e[i].sectors - skip) count = e[i].sectors - skip;
        if (count > 0x100000u >> shift) count = 0x100000u >> shift; // 1 MiB per USB request, like the app and plugin
        int res = rawRead(fsa, out + done, 1u << shift, count, e[i].sector + skip, dev);
        if (res < 0) return res;
        done += count << shift;
    }
    return (int) want;
}
static int mapOpen(int *fsa) {
    int dev = -1;
    *fsa    = svcOpen("/dev/fsa", 0);
    if (*fsa < 0) return -1;
    if (rawOpen(*fsa, S.map->device, &dev) < 0 || dev < 0) {
        svcClose(*fsa);
        return -1;
    }
    return dev;
}
static void mapClose(int fsa, int dev) {
    rawClose(fsa, dev);
    svcClose(fsa);
}

// Takes over the map in the request, checks it, and replies with a checksum per file of the first sector of each of its
// extents and its last sector. The app compares them with its own reads before it relies on the map.
static int mapSet(ipcmessage *m) {
    mapFree();
    uint32_t len = m->ioctl.length_in - 4;
    if (m->ioctl.length_in < 4 + sizeof(USBLDRMapHeader) || len > 0x4000) return 29;
    USBLDRMapHeader *h = svcAllocAlign(HEAP, len, 0x40);
    if (!h) return 22;
    memcpy(h, &m->ioctl.buffer_in[1], len);
    S.map = h;
    // Counts are checked one by one first, so the size sum can't overflow
    if (h->magic != USBLDR_MAP_MAGIC || (h->sectorSize != 512 && h->sectorSize != 1024 && h->sectorSize != 2048 && h->sectorSize != 4096) ||
        h->fileCount == 0 || h->fileCount > 0x100 || h->extentCount > 0x1000 ||
        sizeof *h + h->fileCount * sizeof(USBLDRMapFile) + h->extentCount * sizeof(USBLDRMapExtent) > len ||
        !m->ioctl.buffer_io || m->ioctl.length_io < 4 + 4 * h->fileCount) {
        mapFree();
        return 29;
    }
    h->device[sizeof h->device - 1] = 0;
    const USBLDRMapFile *f   = (const USBLDRMapFile *) (h + 1);
    const USBLDRMapExtent *e = (const USBLDRMapExtent *) (f + h->fileCount);
    int fsa = -1, dev = -1, res = 22;
    uint8_t *buf = svcAllocAlign(HEAP, 0x1000, 0x40);
    if (!buf || (dev = mapOpen(&fsa)) < 0) goto out;
    for (uint32_t i = 0; i < h->fileCount; i++) {
        if (f[i].size == 0 || f[i].extentCount > h->extentCount || f[i].firstExtent > h->extentCount - f[i].extentCount) goto out;
        uint32_t sum = 0x811C9DC5;
        for (uint32_t k = 0; k <= f[i].extentCount; k++) {
            uint32_t pos = k < f[i].extentCount ? e[f[i].firstExtent + k].fileOffset : (f[i].size - 1) & ~(h->sectorSize - 1);
            int n        = mapRead(fsa, dev, &f[i], pos, buf, h->sectorSize);
            if (n <= 0) goto out;
            for (int b = 0; b < n; b++) sum = (sum ^ buf[b]) * 0x01000193;
        }
        m->ioctl.buffer_io[1 + i] = sum;
    }
    m->ioctl.buffer_io[0] = USBLDR_MAP_MAGIC;
    res        = 0;
out:
    if (dev >= 0) mapClose(fsa, dev);
    if (buf) svcFree(HEAP, buf);
    LOG("code map: %d files, %s, result %d", h->fileCount, h->device, res);
    if (res) mapFree();
    return res;
}

// ---- hooks

static bool isHostRpx(const char *name) { return startsWith(name, "safe.rpx") || startsWith(name, "ply.rpx"); }
static bool isGameRpx(const char *name) { // the host asks for it by the name setProgramName gave it
    const char *g = S.dir.rpxName;
    if (!*g) return false;
    for (; *g; g++, name++) {
        char a = *g, b = *name;
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return false;
    }
    return *name == 0;
}
static bool isHostTitle(uint64_t id) { // Daily Log
    return id == 0x000500101004C000ull || id == 0x000500101004C100ull || id == 0x000500101004C200ull;
}

// One piece of a file (the loader asks for up to 4 MiB at a time). < 0: not there, or an error
static int serve(const char *name, uint32_t pos, void *out, uint32_t len) {
    int res = -1;
    if (startsWith(S.dir.codeDir, USBLDR_MAP_CODEDIR)) {
        const USBLDRMapFile *f = S.map ? mapFind(name) : NULL;
        if (!f) return -1;
        if (pos == 0) LOG("%s from the USB drive, %d bytes", name, f->size);
        int fsa, dev = mapOpen(&fsa);
        if (dev >= 0) {
            res = mapRead(fsa, dev, f, pos, out, len & ~(S.map->sectorSize - 1));
            mapClose(fsa, dev);
        }
    } else { // copied to the SD card
        const char *mount = "/vol/storage_iosu_homebrew";
        char path[384];
        uint32_t n = append(path, 0, sizeof path, mount);
        n          = append(path, n, sizeof path, "/");
        n          = append(path, n, sizeof path, S.dir.codeDir);
        n          = append(path, n, sizeof path, "/");
        append(path, n, sizeof path, name);
        if (pos == 0) LOG("%s", path);
        int got = 0;
        sdMount(mount, true);
        res = doLoadFile(path, NULL, out, len, pos, &got, 0);
        if (res >= 0) res = got > 0 ? got : 0;
        if (res < 0x400000) sdMount(mount, false); // the whole file has been read, or it failed
    }
    if (res < 0) LOG("reading %s at %d failed: %d", name, pos, res);
    return res;
}

// MCP's LoadFile, for a file in an app's own code folder, first looks up the app that asks: this replaces that call. By
// then its local variables hold the request, and their place follows from the call's second argument. If the lookup returns anything but 0, LoadFile stops, and returns the
// value it has for the bytes read, unless the lookup's result is negative.
#define LOADFILE_LOOKUP        0x0501ccf6
#define LOADFILE_LOOKUP_TARGET (0x0501c360 | 1)
typedef struct {
    void *out;
    uint32_t len;
    const char *name;
    uint32_t pos;
    uint8_t unk[0x510 - 0x10];
    uint32_t app; // the lookup's result goes here
    int got;      // starts as len
} LoadFileLocals;
_Static_assert(__builtin_offsetof(LoadFileLocals, got) == 0x514, "LoadFileLocals");

static bool loadFile(LoadFileLocals *l) {
    bool host = isHostRpx(l->name) || (S.armed && isGameRpx(l->name));
    if (l->pos == 0 && endsWith(l->name, ".rpx")) { // another app starts
        S.served = false;
        if (S.started) { // the one after the game
            S.armed = false;
            mapFree();
        }
        S.started = true;
    }
    // The host's own .rpx becomes the game's. Libraries: only once the loader falls back to the app's own code folder
    // (coreinit.rpl and the like are found earlier, as system files, and don't get here).
    if (!S.armed || !(host || (S.served && endsWith(l->name, ".rpl")))) return false;
    int res = serve(host ? S.dir.rpxName : l->name, l->pos, l->out, l->len);
    if (res < 0) return false;
    if (host) S.served = true;
    l->got = res;
    return true;
}

static int lookupHook(int process, uint8_t *appOut, int r2, int r3, int (*original)(int, uint8_t *, int, int)) {
    if (S.armed && process == 14 + 7) { // the app in the foreground
        iosWaitSemaphore(gLock, 0);
        bool done = S.armed && loadFile((LoadFileLocals *) (appOut - __builtin_offsetof(LoadFileLocals, app)));
        iosSignalSemaphore(gLock);
        if (done) return 1;
    }
    return original(process, appOut, r2, r3);
}

// The loader names the main program after its file, and a game's libraries can link to it by that name: Mario Party 10's
// boot.rpl imports from "tenst". So the start information gets the game's file name in place of the host's. The name is
// looked for, as its offset isn't documented; unless there's exactly one, with room after it, nothing is changed.
static int setProgramName(TitleInfo *info) {
    char *b = (char *) info;
    int at  = -1;
    uint32_t old = 0, n = 0;
    while (S.dir.rpxName[n]) n++;
    if (n < 5 || !endsWith(S.dir.rpxName, ".rpx")) return -1;
    for (int i = 0x14; i < 0x111C - 9; i++) {
        uint32_t len = startsWith(b + i, "ply.rpx") ? 7 : startsWith(b + i, "safe.rpx") ? 8 : 0;
        if (!len || b[i + len]) continue;
        if (at >= 0) return -1;
        at  = i;
        old = len;
    }
    if (at < 0 || at + n + 1 > 0x111C) return -1;
    for (uint32_t i = old; i <= n; i++) if (b[at + i]) return -1;
    for (uint32_t i = 0; i < n || i < old; i++) b[at + i] = i < n ? S.dir.rpxName[i] : 0;
    return at;
}

// The game's arguments. MCP has already split the host's start line (cos.xml's argstr, 0x1000 bytes at 0x1C): a 0 in place
// of each space, a space in place of each '?', and the address of each part in argv (64 entries at 0x101C). The addresses
// are those of MCP's own copy, in every copy, so the new ones follow from the first, the program name's.
// Returns the number of parts, 1 if there are no arguments or they can't be set.
#define ARGSTR      0x1C
#define ARGSTR_SIZE 0x1000
#define ARGV_MAX    62 // like MCP
static int setArguments(TitleInfo *info, int nameAt) {
    char *line     = (char *) info + ARGSTR;
    uint32_t *argv = (uint32_t *) (line + ARGSTR_SIZE);
    uint32_t n = length(S.dir.rpxName), args = length(S.args);
    if (nameAt != ARGSTR || args == 0 || n + 1 + args + 1 > ARGSTR_SIZE || argv[0] == 0 || argv[1] != 0) return 1;
    for (uint32_t i = n; i < n + 1 + args + 1; i++) if (line[i]) return 1;
    int count = 1;
    for (uint32_t i = 0; i < args; i++) count += i == 0 || S.args[i - 1] == ' ';
    if (count > ARGV_MAX) return 1;
    count = 1;
    for (uint32_t i = 0; i < args; i++) {
        char c = S.args[i];
        if (i == 0 || S.args[i - 1] == ' ') argv[count++] = argv[0] + n + 1 + i;
        line[n + 1 + i] = c == ' ' ? 0 : c == '?' ? ' ' : c;
    }
    return count;
}

static void setTitleInfo(TitleInfo *info) {
    // The same as Mocha gives homebrew: all permissions and more memory ...
    bool dlp = false;
    for (int i = 0; i < 19; i++) {
        if (!dlp && info->permissions[i].group == 0) {
            info->permissions[i].group = 25;
            dlp                        = true;
        }
        info->permissions[i].mask = 0xFFFFFFFFFFFFFFFFull;
    }
    info->codegen_size  = 0x02000000;
    info->codegen_core  = 0x80000001;
    info->max_size      = 0x40000000;
    info->max_codesize  = 0x04000000;
    info->avail_size    = 0;
    info->overlay_arena = 0;
    for (int i = 0; i < 3; i++) {
        info->stack[i] = info->redzone[i] = 0;
        info->exception_stack[i]          = 0x1000;
    }
    if (!S.cosValid) return;
    // ... then the game's own values, where its cos.xml has them (0xFFFFFFFF: it doesn't)
#define SET(field, value) if ((value) != 0xFFFFFFFF) info->field = (value)
    SET(max_size, S.cos.max_size);
    SET(avail_size, S.cos.avail_size);
    SET(codegen_size, S.cos.codegen_size);
    SET(codegen_core, S.cos.codegen_core);
    SET(max_codesize, S.cos.max_codesize);
    SET(overlay_arena, S.cos.overlay_arena);
    SET(workarea_blocks, S.cos.num_workarea_heap_blocks);
    SET(codearea_blocks, S.cos.num_codearea_heap_blocks);
    for (int i = 0; i < 3; i++) {
        SET(stack[i], S.cos.default_stack_size[i]);
        SET(redzone[i], S.cos.default_redzone_size[i]);
        SET(exception_stack[i], S.cos.exception_stack_size[i]);
    }
    SET(sdkVersion, S.cos.sdk_version);
}

// The last call of MCP's title preparation, a copy into info + 0x124C that runs on every path. By then the values of
// cos.xml and app.xml are in place, both in info and in MCP's own copy.
#define PREPARE_TAIL        0x0501de6a
#define PREPARE_TAIL_TARGET (0x05058ff8 | 1)
#define MCP_TITLE_INFO      ((TitleInfo *) 0x050b8228)

static int prepareHook(uint32_t to, uint32_t b, uint32_t c, uint32_t d, int (*original)(uint32_t, uint32_t, uint32_t, uint32_t)) {
    int res         = original(to, b, c, d);
    TitleInfo *info = (TitleInfo *) (to - 0x124C);
    if (!S.armed || !isHostTitle(info->titleId)) return res;
    iosWaitSemaphore(gLock, 0);
    if (S.armed) {
        int at = setProgramName(info), at2 = -2, parts = setArguments(info, at), parts2 = 0;
        setTitleInfo(info);
        if (info != MCP_TITLE_INFO && MCP_TITLE_INFO->titleId == info->titleId) {
            at2    = setProgramName(MCP_TITLE_INFO);
            parts2 = setArguments(MCP_TITLE_INFO, at2);
            setTitleInfo(MCP_TITLE_INFO);
        }
        LOG("program name %s at %d, %d, %d/%d parts, arguments: %s", S.dir.rpxName, at, at2, parts, parts2, S.args);
        LOG("host gets max_size %08X codesize %08X codegen %08X/%08X sdkVersion %d", info->max_size, info->max_codesize,
            info->codegen_size, info->codegen_core, info->sdkVersion);
    }
    iosSignalSemaphore(gLock);
    return res;
}

// ---- /dev/usbldr

static void setArgs(const uint8_t *text, uint32_t size) { // size with the 0 at the end; too long: none
    if (size > sizeof S.args) size = 0;
    memcpy(S.args, text, size);
    S.args[size ? size - 1 : 0] = 0;
}

static int setCodeDir(ipcmessage *m) {
    const uint32_t *in = m->ioctl.buffer_in;
    if (m->ioctl.length_in < 4 + sizeof S.dir) return 29;
    S.armed = false;
    memcpy(&S.dir, &in[1], sizeof S.dir);
    S.dir.codeDir[sizeof S.dir.codeDir - 1] = S.dir.rpxName[sizeof S.dir.rpxName - 1] = 0;
    if (!startsWith(S.dir.codeDir, USBLDR_MAP_CODEDIR)) mapFree(); // this game's code is on the SD card
    S.cosValid = false;
    if (m->ioctl.length_in >= 4 + sizeof S.dir + sizeof S.cos) {
        memcpy(&S.cos, (const uint8_t *) &in[1] + sizeof S.dir, sizeof S.cos);
        S.cosValid = S.cos.magic == USBLDR_COS_MAGIC && S.cos.max_size != 0 && S.cos.max_size != 0xFFFFFFFF;
    }
    const uint32_t argsAt = 4 + sizeof S.dir + sizeof S.cos;
    setArgs((const uint8_t *) in + argsAt, m->ioctl.length_in > argsAt ? m->ioctl.length_in - argsAt : 0);
    S.started = S.served = false;
    S.armed   = true;
    LOG("next Daily Log start runs %s from %s", S.dir.rpxName, S.dir.codeDir);
    return 0;
}

// The Aroma plugin does the game's side of the work (content, updates, DLC, saves). It's packed in here (aroma_plugin.S), so
// that there's one file to install; the app fetches it and hands it to Aroma.
extern const uint8_t gAromaPlugin[] __attribute__((visibility("hidden"))), gAromaPluginEnd[] __attribute__((visibility("hidden")));

static uint32_t pluginSize(void) { return (uint32_t) (gAromaPluginEnd - gAromaPlugin); }
static uint32_t pluginSum(void) {
    static uint32_t sum;
    if (!sum) {
        sum = 0x811C9DC5;
        for (uint32_t i = 0; i < pluginSize(); i++) sum = (sum ^ gAromaPlugin[i]) * 0x01000193;
    }
    return sum;
}
static int getPlugin(ipcmessage *m) {
    if (m->ioctl.length_in < 8 || !m->ioctl.buffer_io) return (int) IOS_ERROR_INVALID_ARG;
    uint32_t at = m->ioctl.buffer_in[1], n = m->ioctl.length_io;
    if (at > pluginSize()) return (int) IOS_ERROR_INVALID_ARG;
    if (n > pluginSize() - at) n = pluginSize() - at;
    memcpy(m->ioctl.buffer_io, gAromaPlugin + at, n);
    return (int) n;
}

// The app's note for the Aroma plugin. The app is gone when the game starts and its memory with it, this isn't
static char gLaunch[USBLDR_LAUNCH_MAX];
static uint32_t gLaunchSize, gLaunchTaken; // gLaunchTaken: its size once it has been asked for

static int setLaunch(ipcmessage *m) {
    uint32_t n  = m->ioctl.length_in - 4;
    gLaunchSize = gLaunchTaken = 0;
    if (n > sizeof gLaunch) return (int) IOS_ERROR_INVALID_ARG;
    memcpy(gLaunch, &m->ioctl.buffer_in[1], n);
    gLaunchSize = n;
    return 0;
}
static int takeLaunch(ipcmessage *m) {
    uint32_t n = gLaunchSize;
    if (!n) return 0;
    if (!m->ioctl.buffer_io || m->ioctl.length_io < n) return (int) IOS_ERROR_INVALID_ARG;
    memcpy(m->ioctl.buffer_io, gLaunch, n);
    gLaunchSize  = 0; // one launch only
    gLaunchTaken = n; // or again for relaunch()
    LOG("the game has its launch note, %d bytes", (int) n);
    return (int) n;
}

// Some games start themselves again with other arguments to switch modes: Call of Duty: Black Ops II and Ghosts for
// multiplayer, SteamWorld Collection for the game picked in its menu. Without this the console would start Daily Log.
// The game that asks is still running and may load libraries until it's gone, so S.served stays. It may also ask again
// until then (SteamWorld Collection does so twice): not started, but with the note waiting. The last request counts.
static int relaunch(ipcmessage *m) {
    if (!S.armed || !gLaunchTaken || (!S.started && !gLaunchSize)) return (int) IOS_ERROR_INVALID_ARG;
    setArgs((const uint8_t *) &m->ioctl.buffer_in[1], m->ioctl.length_in - 4);
    gLaunchSize = gLaunchTaken;
    S.started   = false;
    LOG("%s starts again, arguments: %s", S.dir.rpxName, S.args);
    return 0;
}

static int command(ipcmessage *m) {
    if (m->ioctl.command != USBLDR_IOCTL || !m->ioctl.buffer_in || m->ioctl.length_in < 4) return (int) IOS_ERROR_INVALID_ARG;
    int res = (int) IOS_ERROR_INVALID_ARG;
    iosWaitSemaphore(gLock, 0);
    switch (m->ioctl.buffer_in[0]) {
        case IPC_USBLDR_PATCH_VERSION:
            if (!m->ioctl.buffer_io || m->ioctl.length_io < 8) break;
            m->ioctl.buffer_io[0] = USBLDR_WAFEL_MAGIC;
            m->ioctl.buffer_io[1] = USBLDR_WAFEL_VERSION;
            if (m->ioctl.length_io >= 16) {
                m->ioctl.buffer_io[2] = pluginSize();
                m->ioctl.buffer_io[3] = pluginSum();
            }
            res = 0;
            break;
        case IPC_USBLDR_GET_AROMA_PLUGIN: res = getPlugin(m); break;
        case IPC_USBLDR_SET_LAUNCH: res = setLaunch(m); break;
        case IPC_USBLDR_TAKE_LAUNCH: res = takeLaunch(m); break;
        case IPC_USBLDR_RELAUNCH: res = relaunch(m); break;
        case IPC_CUSTOM_USBLDR_SET_CODE_MAP: res = mapSet(m); break;
        case IPC_CUSTOM_USBLDR_SET_CODE_DIR: res = setCodeDir(m); break;
    }
    iosSignalSemaphore(gLock);
    return res;
}

static uint8_t gStack[0x2000] __attribute__((aligned(0x20)));
static u32 gQueue[0x10];

static u32 deviceThread(void *arg) {
    int queue = iosCreateMessageQueue(gQueue, sizeof gQueue / sizeof *gQueue);
    int res   = queue < 0 ? queue : iosRegisterResourceManager(USBLDR_DEVICE, queue);
    LOG(USBLDR_RELEASE ", protocol %d, %s: %d", USBLDR_WAFEL_VERSION, USBLDR_DEVICE, res);
    if (res < 0) return 0;
    while (true) {
        ipcmessage *m;
        if (iosReceiveMessage(queue, &m, 0) < 0) {
            usleep(10000);
            continue;
        }
        switch (m->command) {
            case IOS_OPEN:
            case IOS_CLOSE: res = 0; break;
            case IOS_IOCTL: res = command(m); break;
            default: res = (int) IOS_ERROR_UNKNOWN_VALUE;
        }
        iosResourceReply(m, (u32) res);
    }
}

// ---- the loader as a title of the system
//
// MCP looks for titles on every drive that shows up, and one of those is a drive in RAM, which MCP itself formats at every
// cold start and uses for temporary files. A table says for each kind of drive which folder has the titles. The RAM drive has
// no entry; the one for SD cards labelled "GM", in Nintendo's own card format, is unused and is changed here to be it:
// /vol/storage_ramdisk01/sys/cache/a/<title id, high half>/<low half>/{code,content,meta}.

typedef struct {
    const char *device;     // "sdcard", without the number
    uint32_t zero;
    const char *titleDevice; // what the title list says
    const char *label;       // the volume's label has to be this; NULL: any
    const char *fileSystem;
    const char *volume;      // mounted at /vol/storage_<volume><number>
    const char *subfolder;   // NULL: mount all of it
    const char *titles;
    const char *appXml;
    const char *mountedAt;   // NULL: made from volume and number
    const char *onlyHigh;
    uint32_t appTypes;       // the app type's top byte may only have these bits
    uint32_t ejectMask;
    uint32_t mount, unmount;
    uint8_t labelLength, depth, makeFolders, removable;
    uint32_t flags;          // 1: on retail consoles too (the SD card entries are for development ones only). 2, 4: this entry is the last and the first of the drive, so the drive counts as scanned after it
} TitleSource;
_Static_assert(sizeof(TitleSource) == 0x44, "TitleSource");
#define RAM_TITLES  ((TitleSource *) 0x0507106C)
#define USB_TITLES  ((const TitleSource *) 0x05070E08) // the entry for USB drives: its mount functions are right for the RAM drive too

// The title itself is packed in here (title.S), so that there's one file to install. When the RAM drive has been mounted for
// the search, and before MCP searches, the title's folder is written, unless it's still there (IOSU can restart without
// a cold start).
extern const uint8_t gTitlePack[] __attribute__((visibility("hidden"))), gTitlePackEnd[] __attribute__((visibility("hidden")));
typedef struct { char name[28]; uint32_t size, firstPart, partCount; } PackFile;
typedef struct { uint32_t length, offset; } PackPart; // an offset from PACK_FILL on: the last byte of it, repeated
typedef struct { uint32_t magic, fileCount, partCount, size; PackFile files[]; } Pack;
#define PACK_MAGIC 0x55534C54 // "USLT"
#define PACK_FILL  0xFFFFFF00
#define PACK_BUFFER 0x8000
// Nintendo's file system gives space to folders. MCP gives nearly all of the RAM drive to its own ones right after it has
// formatted it, so there's no room (and none to reserve) anywhere else. 100 MB are for its cache of program files, of which
// 30 are used with the menu running. It clears that cache file by file, by its own names, and leaves other things there.
#define QUOTA_FOLDER  "/sys/cache"
// The path of the title's folder can have 53 characters, this takes 52. ACP refuses more than 54 and has added a / when it
// checks for the second time. The title then waits 30 seconds for its own settings when it starts
#define TITLES_FOLDER QUOTA_FOLDER "/a"
#define LOADER_FOLDER TITLES_FOLDER "/00050000/55534c44/"

enum { FSA_MAKEDIR = 0x07, FSA_REMOVE = 0x08, FSA_OPENFILE = 0x0E, FSA_READFILE = 0x0F, FSA_WRITEFILE = 0x10, FSA_CLOSEFILE = 0x15,
       FSA_STAT = 0x18, FSA_FLUSHQUOTA = 0x1E, FSA_CHMOD = 0x20 };

// out: the reply's words, from the second one on
static int fsaPath(int fd, uint32_t req, const char *path, const char *mode, uint32_t param, uint32_t *out, uint32_t outWords) {
    Fsa *f = fsaBuf();
    if (!f) return -1;
    append((char *) &f->b[4], 0, 0x27F, path);
    if (mode) append((char *) &f->b[0x284], 0, 0x10, mode);
    else f->w[0x284 / 4] = param;
    int res = svcIoctl(fd, req, f, 0x520, OUT(f), 0x293);
    if (outWords) memcpy(out, OUT(f) + 1, outWords * 4);
    svcFree(HEAP, f);
    return res;
}
// The RAM drive has owners and permissions, and the title is read by other processes than this one
static void letAllRead(int fd, const char *path) {
    Fsa *f = fsaBuf();
    if (!f) return;
    append((char *) &f->b[4], 0, 0x27F, path);
    f->w[0x284 / 4] = 0x666;
    f->w[0x288 / 4] = 0x777; // which of the bits to set
    int res = svcIoctl(fd, FSA_CHMOD, f, 0x520, OUT(f), 0x293);
    svcFree(HEAP, f);
    if (res < 0) LOG("title: permissions of %s: %08X", path, res);
}
static int fileClose(int fd, uint32_t handle) {
    Fsa *f = fsaBuf();
    if (!f) return -1;
    f->w[1] = handle;
    int res = svcIoctl(fd, FSA_CLOSEFILE, f, 0x520, OUT(f), 0x293);
    svcFree(HEAP, f);
    return res;
}
static int fileTransfer(int fd, uint32_t req, uint32_t handle, void *data, uint32_t len) {
    Fsa *f = fsaBuf();
    if (!f) return -1;
    f->w[0x08 / 4] = 1;
    f->w[0x0C / 4] = len;
    f->w[0x14 / 4] = handle;
    int res = req == FSA_READFILE ? fsaVec(fd, f, req, 1, 2, data, len) : fsaVec(fd, f, req, 2, 1, data, len);
    svcFree(HEAP, f);
    return res;
}

// The next bytes of a packed file, from part *part and *done bytes into it
static void unpack(const PackPart *parts, uint32_t *part, uint32_t *done, uint8_t *out, uint32_t len) {
    while (len) {
        const PackPart *p = &parts[*part];
        uint32_t n        = p->length - *done < len ? p->length - *done : len;
        if (p->offset >= PACK_FILL) memset(out, (int) (p->offset & 0xFF), n);
        else memcpy(out, gTitlePack + p->offset + *done, n);
        out += n;
        len -= n;
        *done += n;
        if (*done == p->length) {
            *done = 0;
            ++*part;
        }
    }
}
static int writeFile(int fd, const char *path, const PackFile *file, const PackPart *parts, uint8_t *buf) {
    uint32_t handle, part = file->firstPart, done = 0;
    int res = fsaPath(fd, FSA_OPENFILE, path, "w", 0, &handle, 1);
    if (res < 0) return res;
    for (uint32_t at = 0, n; at < file->size && res >= 0; at += n) {
        n = file->size - at < PACK_BUFFER ? file->size - at : PACK_BUFFER;
        unpack(parts, &part, &done, buf, n);
        res = fileTransfer(fd, FSA_WRITEFILE, handle, buf, n);
        if (res >= 0 && (uint32_t) res != n) res = -1; // the drive is full
    }
    int closed = fileClose(fd, handle);
    return res < 0 ? res : closed;
}
static bool titleIsCurrent(int fd, char *path, uint32_t folder, const Pack *pack, const PackPart *parts, uint8_t *buf) {
    for (uint32_t i = 0; i < pack->fileCount; i++) {
        uint32_t stat[5]; // flags, permissions, owner, group, size
        append(path, folder, 0x80, pack->files[i].name);
        if (fsaPath(fd, FSA_STAT, path, NULL, 5, stat, 5) < 0 || stat[4] != pack->files[i].size) return false;
    }
    // path is the last file now, which names the build
    const PackFile *last = &pack->files[pack->fileCount - 1];
    uint32_t handle, part = last->firstPart, done = 0;
    if (last->size > PACK_BUFFER / 2 || fsaPath(fd, FSA_OPENFILE, path, "r", 0, &handle, 1) < 0) return false;
    int got = fileTransfer(fd, FSA_READFILE, handle, buf, last->size);
    fileClose(fd, handle);
    unpack(parts, &part, &done, buf + PACK_BUFFER / 2, last->size);
    return got == (int) last->size && !memcmp(buf, buf + PACK_BUFFER / 2, last->size);
}
static void updateTitle(const char *drive) {
    const Pack *pack      = (const Pack *) gTitlePack;
    const PackPart *parts = (const PackPart *) &pack->files[pack->fileCount];
    if (pack->magic != PACK_MAGIC || pack->size != (uint32_t) (gTitlePackEnd - gTitlePack) || pack->fileCount < 2) return;
    int fd = svcOpen("/dev/fsa", 0);
    if (fd < 0) return;
    static char path[0x80];
    uint8_t *buf    = svcAllocAlign(HEAP, PACK_BUFFER, 0x40);
    uint32_t folder = append(path, append(path, 0, sizeof path, drive), sizeof path, LOADER_FOLDER);
    if (!buf) {
        LOG("title: no memory");
    } else if (titleIsCurrent(fd, path, folder, pack, parts, buf)) {
        LOG("title: up to date");
    } else {
        static char quota[0x40];
        append(quota, append(quota, 0, sizeof quota, drive), sizeof quota, QUOTA_FOLDER);
        int res = 0;
        // app.xml and the build's name, the last two, go first and come back last: MCP doesn't list what has no app.xml
        for (uint32_t i = pack->fileCount - 2; i < pack->fileCount; i++) {
            append(path, folder, sizeof path, pack->files[i].name);
            fsaPath(fd, FSA_REMOVE, path, NULL, 0, NULL, 0);
        }
        for (uint32_t i = 0; i < pack->fileCount && res >= 0; i++) {
            append(path, folder, sizeof path, pack->files[i].name);
            for (uint32_t k = length(drive) + 1; path[k]; k++) { // the folders on the way
                if (path[k] != '/') continue;
                path[k] = 0;
                if (fsaPath(fd, FSA_MAKEDIR, path, NULL, 0x666, NULL, 0) >= 0) letAllRead(fd, path); // or it's there already
                path[k] = '/';
            }
            res = writeFile(fd, path, &pack->files[i], parts, buf);
            if (res < 0) LOG("title: %s: %08X", path, res);
            else letAllRead(fd, path);
            int flushed = fsaPath(fd, FSA_FLUSHQUOTA, quota, NULL, 0, NULL, 0); // else its journal may fill up
            if (flushed < 0) LOG("title: saving: %08X", flushed);
        }
        if (res >= 0) LOG("title: written, %d files", pack->fileCount);
    }
    if (buf) svcFree(HEAP, buf);
    svcClose(fd);
}

// In place of the entry's mount function
static int mountRam(const char *device, const char *folder, const char *at, uint32_t arg) {
    int res = ((int (*)(const char *, const char *, const char *, uint32_t)) USB_TITLES->mount)(device, folder, at, arg);
    if (res == 0) updateTitle(at);
    return res;
}

static void addRamTitles(void) {
    TitleSource *t = RAM_TITLES;
    if (strcmp(t->device, "sdcard") || strcmp(t->volume, "sdcard_gm") || strcmp(t->fileSystem, "atfs") || t->appTypes != 0xD8000000 ||
        strcmp(USB_TITLES->device, "usb") || USB_TITLES->mount != 0x05015C7D || USB_TITLES->unmount != 0x05015B95) {
        LOG("the title table isn't as expected, the loader stays off the menu");
        return;
    }
    t->device      = "ramdisk";
    t->titleDevice = "mlc"; // the Wii U Menu leaves out titles from drives it doesn't know. The path still says where it is
    t->label = NULL;
    t->labelLength = 0;
    t->fileSystem  = "wfs";
    t->volume      = "ramdisk";
    t->titles      = TITLES_FOLDER;
    t->mountedAt   = NULL;
    t->mount       = (uint32_t) mountRam;
    t->unmount     = USB_TITLES->unmount;
    t->depth       = 2;
    t->flags       = 7;
    LOG("titles on the RAM drive: " TITLES_FOLDER);
}

// The Wii U Menu and MCP check a title before it starts. The loader's own has no title.tmd and no ticket, those come from
// Nintendo. The checks still run, and only when one refuses the loader's title ID, the answer becomes yes. Every other
// title gets the system's own answer.
#define LOADER_TITLE "\x00\x05\x00\x00\x55\x53\x4C\x44"
static bool isLoader(const void *titleId) { return titleId && !memcmp(titleId, LOADER_TITLE, 8); }

// The title's version, for the menu (ioctlv 0x150). In: title ID, 3 more. Out: 16 bits
#define VERSION_CALL        0x050244ce
#define VERSION_CALL_TARGET (0x0500f184 | 1)
#define NO_TMD              ((int) 0xFFFBFFC3) // comes after the check of the request's sizes
typedef struct {
    uint32_t unk[9], request, nIn, nOut;
    const Vec *vec;
} VersionRequest;

static int versionHook(uint32_t a, uint32_t b, uint32_t c, uint32_t d, int (*original)(uint32_t, uint32_t, uint32_t, uint32_t)) {
    int res      = original(a, b, c, d);
    const Vec *v = ((const VersionRequest *) a)->vec;
    if (res != NO_TMD || !isLoader(v[0].ptr)) return res;
    memset(v[4].ptr, 0, 2);
    return 0;
}

// Is there a ticket? Called with a title's record, which starts with its ID and may be at an odd address. From the
// menu's question (MCP_RightCheckLaunchable) and three places in MCP's title preparation
static const uint32_t gTicketCalls[] = {0x0501d9b4, 0x0501dce6, 0x0501eb2c, 0x05023ee0};
#define TICKET_CALLS       (sizeof gTicketCalls / sizeof *gTicketCalls)
#define TICKET_CALL_TARGET (0x05023d70 | 1)

static int ticketHook(uint32_t a, uint32_t b, uint32_t c, uint32_t d, int (*original)(uint32_t, uint32_t, uint32_t, uint32_t)) {
    int res = original(a, b, c, d);
    return res && isLoader((const void *) a) ? 0 : res;
}

// ---- entry points

// The address a Thumb BL at addr calls, with bit 0 set; 0 if there's something else
static uint32_t callTarget(uint32_t addr) {
    const uint16_t *op = (const uint16_t *) ios_elf_vaddr_to_paddr(addr);
    if (op[0] >> 11 != 0x1E || op[1] >> 11 != 0x1F) return 0;
    int32_t off = (int32_t) ((uint32_t) (op[0] & 0x7FF) << 21) >> 9;
    return (addr + 4 + (uint32_t) off + (uint32_t) ((op[1] & 0x7FF) << 1)) | 1;
}

// Runs in the kernel, before IOSU starts. If the system isn't the expected one, nothing is changed, and without the device
// the app knows that the plugin isn't active.
static bool gActive, gTitles;
__attribute__((target("arm"))) void kern_main() {
    if (callTarget(LOADFILE_LOOKUP) != LOADFILE_LOOKUP_TARGET || callTarget(PREPARE_TAIL) != PREPARE_TAIL_TARGET) {
        debug_printf("usbldr: unknown system version, or another plugin has hooked the same calls. Not active.\n");
        return;
    }
    // Not the _with_regs version: that one cleans up the stack wrongly for Thumb code (Stroopwafel f25549d)
    trampoline_t_blreplace(LOADFILE_LOOKUP, lookupHook);
    trampoline_t_blreplace(PREPARE_TAIL, prepareHook);
    gActive = true;
    debug_printf("usbldr: hooks set\n");

    // The loader's title. Games still work without it, through the .wuhb
    gTitles = callTarget(VERSION_CALL) == VERSION_CALL_TARGET;
    for (uint32_t i = 0; i < TICKET_CALLS; i++) gTitles &= callTarget(gTicketCalls[i]) == TICKET_CALL_TARGET;
    if (!gTitles) return;
    trampoline_t_blreplace(VERSION_CALL, versionHook);
    for (uint32_t i = 0; i < TICKET_CALLS; i++) trampoline_t_blreplace(gTicketCalls[i], ticketHook);
}

// Runs in MCP before its main thread
void mcp_main() {
    if (!gActive) return;
    if (gTitles) addRamTitles();
    gLock = iosCreateSemaphore(1, 1);
    if (gLock < 0) return; // no device, so S.armed is never set and the hooks only pass on
    int thread = iosCreateThread(deviceThread, NULL, (u32 *) (gStack + sizeof gStack), sizeof gStack, 0x78, 1);
    if (thread >= 0) iosStartThread(thread);
}
