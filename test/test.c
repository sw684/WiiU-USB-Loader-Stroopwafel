// Runs the plugin in QEMU against MCP's real code (a memory dump of your own console, not in this repo) and Stroopwafel's
// real trampolines. Faked: the system calls, the drives and the few system functions that aren't in the dump.
#include "../source/main.c"
#include <setjmp.h>
#include <stdarg.h>

static void semi(int op, const void *arg) {
    register int r0 __asm__("r0") = op;
    register const void *r1 __asm__("r1") = arg;
    __asm__ volatile("svc 0x123456" : "+r"(r0) : "r"(r1) : "memory", "lr");
}
static void print(const char *s) { while (*s) *(volatile uint32_t *) 0x101f1000 = (uint8_t) *s++; }
static void number(uint32_t v) {
    char b[12] = " 00000000";
    for (int i = 0; i < 8; i++) b[8 - i] = "0123456789ABCDEF"[v >> (4 * i) & 15];
    print(b);
}
static int gFails, gChecks;
static void check(const char *what, uint32_t got, uint32_t want) {
    gChecks++;
    if (got == want) return;
    gFails++;
    print("FAIL "); print(what); number(got); print(" expected"); number(want); print("\n");
}

// ---- Stroopwafel and system calls
uintptr_t wafel_plugin_base_addr = 0x05200000;
bool debug_printf_enabled;
uintptr_t ios_elf_vaddr_to_paddr(uintptr_t a) { return a; }
void memcpy16(void *d, const void *s, u32 n) { for (u32 i = 0; i < n / 2; i++) ((volatile u16 *) d)[i] = ((const u16 *) s)[i]; }
void dc_flushrange(const void *p, u32 n) {}
void crash_and_burn(void) { print("crash_and_burn\n"); semi(0x18, (void *) 0x20023); while (1); }
void debug_printf(const char *f, ...) {}
int usleep(u32 t) { return 0; }
static int gHeld, gAllocs, gOpen;
int iosCreateSemaphore(int a, int b) { return 5; }
int iosWaitSemaphore(int s, int t) { check("lock free", gHeld, 0); gHeld = 1; return 0; }
void iosSignalSemaphore(int s) { gHeld = 0; }
int iosCreateMessageQueue(u32 *p, u32 n) { return 1; }
int iosRegisterResourceManager(const char *d, int q) { check("device name", strcmp(d, "/dev/usbldr"), 0); return 0; }
static u32 (*gThread)(void *);
int iosCreateThread(u32 (*p)(void *), void *a, u32 *t, u32 s, int pr, u32 f) { gThread = p; return 3; }
int iosStartThread(int t) { return 0; }
static ipcmessage *gNext;
static jmp_buf gDone;
static int gReply;
int iosReceiveMessage(int q, ipcmessage **m, u32 f) {
    if (!gNext) longjmp(gDone, 1);
    *m = gNext;
    gNext = NULL;
    return 0;
}
int iosResourceReply(ipcmessage *m, u32 r) { gReply = (int) r; return 0; }

static uint8_t gHeap[8][0x8000] __attribute__((aligned(0x40)));
static bool gUsed[8];
void *iosAllocAligned(u32 h, u32 n, u32 a) {
    for (int i = 0; i < 8; i++)
        if (!gUsed[i] && n <= sizeof gHeap[i]) { gUsed[i] = true; gAllocs++; return gHeap[i]; }
    check("allocation", n, 0);
    return NULL;
}
void *iosAlloc(u32 h, u32 n) { return iosAllocAligned(h, n, 4); }
void iosFree(u32 h, void *p) { int i = (int) (((uint8_t *) p - gHeap[0]) / sizeof gHeap[0]); check("free", gUsed[i], 1); gUsed[i] = false; gAllocs--; }

// The fake drive: every byte follows from its place
static uint8_t disk(uint32_t sector, uint32_t i) { return (uint8_t) (sector * 31 + (sector >> 8) * 7 + i * 13 + (i >> 8)); }
static int gReads, gFailReads, gMounted;
// The fake card: what is in each file is kept as a checksum. title.h has those of the real title folder
typedef struct { const char *name; uint32_t size, sum; } CardFile;
static const CardFile kTitle[] = {
#include "title.h"
};
#define TITLE_FILES (sizeof kTitle / sizeof *kTitle)
static struct { char name[96]; uint32_t size, sum; bool there, open; uint8_t start[256]; } gCard[16];
static int gCardFiles, gCardOpen, gReadable, gWritten, gWriteLimit, gListedEarly;
static char gFolders[12][64], gQuotaFolder[64];
static uint32_t gQuota, gUnsaved;
#define MCP_FOLDERS 2 // the ones that MCP has made before
static int gFolderCount;
static int cardFind(const char *name) {
    for (int i = 0; i < gCardFiles; i++) if (!strcmp(gCard[i].name, name)) return i;
    return -1;
}
static bool folderThere(const char *path) { // the folder that path is in
    char up[96];
    strcpy(up, path);
    *strrchr(up, '/') = 0;
    if (!strcmp(up, "/vol/storage_ramdisk01")) return true;
    for (int i = 0; i < gFolderCount; i++) if (!strcmp(gFolders[i], up)) return true;
    return false;
}
static int cardCall(u32 r, const uint32_t *in, uint32_t *out) {
    const char *path = (const char *) in + 4;
    int i;
    if (r != 0x15) check("on the card", strncmp(path, "/vol/storage_ramdisk01", 22), 0);
    switch (r) {
        case 0x07:
            if (!folderThere(path)) return -1;
            for (i = 0; i < gFolderCount; i++) if (!strcmp(gFolders[i], path)) return -2;
            strcpy(gFolders[gFolderCount++], path);
            return 0;
        case 0x08:
            i = cardFind(path);
            if (i < 0 || !gCard[i].there) return -1;
            gCard[i].there = false;
            return 0;
        case 0x0E:
            i = cardFind(path);
            if (!strcmp((const char *) in + 0x284, "w")) {
                if (!folderThere(path)) return -1;
                if (i < 0) i = gCardFiles++;
                strcpy(gCard[i].name, path);
                gCard[i].size = 0; gCard[i].sum = 0x811C9DC5; gCard[i].there = true;
            } else if (i < 0 || !gCard[i].there) return -1;
            gCard[i].open = true;
            gCardOpen++;
            out[1] = 100 + i;
            return 0;
        case 0x15: gCard[in[1] - 100].open = false; gCardOpen--; return 0;
        case 0x18:
            i = cardFind(path);
            if (i < 0 || !gCard[i].there) return -1;
            out[5] = gCard[i].size;
            return 0;
        case 0x1E: check("saves the quota's folder", strcmp(path, gQuotaFolder), 0); gUnsaved = 0; return 0;
        case 0x20:
            check("readable for all", in[0x284 / 4] == 0x666 && in[0x288 / 4] == 0x777, 1);
            gReadable++;
            return 0;
    }
    return -1;
}
static int cardTransfer(u32 r, iovec_s *v) {
    uint32_t *w = v[0].ptr;
    int i = (int) w[5] - 100;
    const uint8_t *d = v[1].ptr;
    check("open file", gCard[i].open, 1);
    check("length", v[1].len, w[2] * w[3]);
    if (r == 0x0F) { memcpy(v[1].ptr, gCard[i].start, gCard[i].size < v[1].len ? gCard[i].size : v[1].len); return (int) (gCard[i].size < v[1].len ? gCard[i].size : v[1].len); }
    if (gWritten >= gWriteLimit) return -5;
    uint32_t used = v[1].len; // files only have the room of a folder with a quota
    for (int k = 0; k < gCardFiles; k++) if (gCard[k].there) used += gCard[k].size;
    if (!gQuotaFolder[0] || strncmp(gCard[i].name, gQuotaFolder, strlen(gQuotaFolder)) || used > gQuota) return -0x3001C;
    gUnsaved++;
    gWritten++;
    // while anything else is written, app.xml mustn't be there
    if (!strstr(gCard[i].name, "app.xml") && !strstr(gCard[i].name, "readme.txt")) {
        int a = cardFind("/vol/storage_ramdisk01/sys/cache/a/00050000/55534c44/code/app.xml");
        gListedEarly += a >= 0 && gCard[a].there;
    }
    for (uint32_t k = 0; k < v[1].len; k++) {
        if (gCard[i].size + k < 256) gCard[i].start[gCard[i].size + k] = d[k];
        gCard[i].sum = (gCard[i].sum ^ d[k]) * 0x01000193;
    }
    gCard[i].size += v[1].len;
    return (int) w[3];
}
int iosOpen(char *n, int m) { check("opens", strcmp(n, "/dev/fsa"), 0); gOpen++; return 9; }
int iosClose(int fd) { gOpen--; return 0; }
int iosIoctl(int fd, u32 r, void *in, u32 il, void *out, u32 ol) {
    if (r == 0x6A) { check("drive", strcmp((char *) in + 4, "/dev/usb01"), 0); ((uint32_t *) out)[1] = 77; }
    if (r == 0x02) gMounted--;
    if (r != 0x6A && r != 0x02 && r != 0x6D) return cardCall(r, in, out);
    return 0;
}
int iosIoctlv(int fd, u32 r, u32 ni, u32 no, iovec_s *v) {
    if (r == 0x01) { gMounted++; return 0; }
    if (r == 0x0F || r == 0x10) return cardTransfer(r, v);
    uint32_t *w = v[0].ptr;
    check("raw read", r, 0x6B);
    check("handle", w[6], 77);
    check("length", v[1].len, w[4] * w[5]);
    if (gFailReads) return -5;
    gReads++;
    for (uint32_t s = 0; s < w[4]; s++)
        for (uint32_t i = 0; i < w[5]; i++) ((uint8_t *) v[1].ptr)[s * w[5] + i] = disk(w[3] + s, i);
    return 0;
}

// ---- system functions that the dump doesn't have, or that would go on to the real file system
static char gPath[384];
static int gOriginals;
static int fakeDoLoadFile(const char *p, const char *p2, uint8_t *out, uint32_t len, uint32_t pos, int *got, uint32_t f) {
    strcpy(gPath, p);
    gOriginals++;
    out[0] = 0xEE;
    *got   = 1234;
    return 0;
}
static int fakeSnprintf(char *d, uint32_t n, const char *f, const char *a, const char *b) { strcpy(d, "ORIGINAL:"); strcat(d, b); return 0; }
static int fakeLocal(void) { return -6; }
static int zero(void) { return 0; }
static int fakeLog(const char *f, ...) { return 0; }
static void *copyTail(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
static void jumpThumb(uint32_t at, void *to) { // 8 bytes: bx pc; nop; b to
    *(volatile uint32_t *) at       = 0x477846C0;
    *(volatile uint32_t *) (at + 4) = 0xEA000000 | ((((uint32_t) to - (at + 4) - 8) >> 2) & 0xFFFFFF);
}

extern const uint8_t dump[], dumpEnd[], dumpData[], dumpDataEnd[];
#define MCP ((uint8_t *) 0x05000000)
static void loadMcp(void) {
    memcpy(MCP, dump, (size_t) (dumpEnd - dump));
    memset(MCP + 0x40000, 0, 0x100000);
    for (const uint32_t *r = (const uint32_t *) dumpData; r < (const uint32_t *) dumpDataEnd; r += 2 + r[1] / 4) memcpy((void *) r[0], r + 2, r[1]);
    jumpThumb(0x05017248, fakeDoLoadFile);
    jumpThumb(0x0502393c, fakeLocal);
    jumpThumb(0x05014cac, zero);
    jumpThumb(0x05059010, fakeSnprintf);
    jumpThumb(0x05058ff8, copyTail);
    *(volatile uint32_t *) 0x0503dcc0 = 0xEA000000 | ((((uint32_t) fakeLog - 0x0503dcc0 - 8) >> 2) & 0xFFFFFF);
    *(volatile uint32_t *) 0x0501c3b4 = 0x05080000; // the table of running apps
    for (int i = 0; i < 8; i++) *(uint8_t *) (0x05080000 + 138 * i + 128) = 4;
    *(volatile uint16_t *) 0x0501de6e = 0xBDF0; // return after the end of the title preparation: pop {r4-r7, pc}
    memset(&S, 0, sizeof S);
    gActive = gTitles = false;
}

// The way Mocha calls it. Also checks that the registers a function must keep are kept.
int callKeeping(void *f, void *arg, uint32_t *bad);
__asm__(".arm\n.global callKeeping\ncallKeeping:\n push {r4-r11, lr}\n push {r2}\n mov r3, r0\n mov r0, r1\n"
        " mov r4, #4\n mov r5, #5\n mov r6, #6\n mov r7, #7\n mov r8, #8\n mov r9, #9\n mov r10, #10\n mov r11, #11\n"
        " blx r3\n sub r4, r4, #4\n sub r5, r5, #5\n sub r6, r6, #6\n sub r7, r7, #7\n sub r8, r8, #8\n sub r9, r9, #9\n"
        " sub r10, r10, #10\n sub r11, r11, #11\n orr r4, r4, r5\n orr r4, r4, r6\n orr r4, r4, r7\n orr r4, r4, r8\n"
        " orr r4, r4, r9\n orr r4, r4, r10\n orr r4, r4, r11\n pop {r2}\n str r4, [r2]\n pop {r4-r11, pc}\n");
static uint8_t gOut[0x480000] __attribute__((aligned(0x40)));
static int load(const char *name, uint32_t pos, uint32_t type, uint32_t pid, uint32_t len) {
    static uint32_t in[0x68 / 4];
    static ipcmessage m;
    memset(in, 0, sizeof in);
    in[4] = pos; in[5] = type; in[6] = pid;
    strcpy((char *) in + 0x28, name);
    m.command = IOS_IOCTL;
    m.ioctl.command = 0x53; m.ioctl.buffer_in = in; m.ioctl.length_in = 0x12D8; m.ioctl.buffer_io = (u32 *) gOut; m.ioctl.length_io = len;
    // MCP compares the request's length with a constant
    m.ioctl.length_in = *(uint32_t *) (((0x0501caf6 + 4) & ~3) + 756);
    gOriginals = 0;
    gPath[0]   = 0;
    memset(gOut, 0xAA, len + 64);
    uint32_t bad;
    int res = callKeeping((void *) (0x0501CAA8 + 1), &m, &bad);
    check("registers kept", bad, 0);
    check("nothing past the buffer", gOut[len], 0xAA);
    check("lock released", gHeld, 0);
    check("all closed", gOpen, 0);
    return res;
}
static int device(void *in, uint32_t inLen, void *out, uint32_t outLen) {
    static ipcmessage m;
    m.command = IOS_IOCTL;
    m.ioctl.command = 100; m.ioctl.buffer_in = in; m.ioctl.length_in = inLen; m.ioctl.buffer_io = out; m.ioctl.length_io = outLen;
    gNext = &m;
    if (!setjmp(gDone)) gThread(NULL);
    check("lock released", gHeld, 0);
    return gReply;
}

static struct { uint32_t command; USBLDRMapHeader h; USBLDRMapFile f[2]; USBLDRMapExtent e[3]; } gMap;
static void sendMap(uint32_t shift) {
    uint32_t ss = 1u << shift, out[3] = {0};
    memset(&gMap, 0, sizeof gMap);
    gMap.command = 0xE1;
    gMap.h = (USBLDRMapHeader){USBLDR_MAP_MAGIC, ss, 2, 3, "/dev/usb01"};
    strcpy(gMap.f[0].name, "Game.rpx");
    gMap.f[0].size = 0x480123; gMap.f[0].firstExtent = 0; gMap.f[0].extentCount = 2;
    strcpy(gMap.f[1].name, "Lib.rpl");
    gMap.f[1].size = 777; gMap.f[1].firstExtent = 2; gMap.f[1].extentCount = 1;
    gMap.e[0] = (USBLDRMapExtent){0, 1000, 0x150000 >> shift};
    gMap.e[1] = (USBLDRMapExtent){0x150000, 90000, 0x340000 >> shift};
    gMap.e[2] = (USBLDRMapExtent){0, 5555, 8};
    check("map accepted", device(&gMap, sizeof gMap, out, sizeof out), 0);
    check("map reply", out[0], USBLDR_MAP_MAGIC);
    uint32_t sum = 0x811C9DC5; // of Lib.rpl: its first sector, then its last
    for (int k = 0; k < 2; k++) {
        uint32_t pos = k ? 776 & ~(ss - 1) : 0, n = 777 - pos < ss ? 777 - pos : ss;
        for (uint32_t i = 0; i < n; i++) sum = (sum ^ disk(5555 + (pos >> shift), i)) * 0x01000193;
    }
    check("checksum", out[2], sum);
}
static struct { uint32_t command; USBLDRCodeDirInfo d; USBLDRCosValues c; } gDir;
static void arm(const char *dir) {
    memset(&gDir, 0xFF, sizeof gDir);
    gDir.command = 0xE0;
    strcpy(gDir.d.codeDir, dir);
    strcpy(gDir.d.rpxName, "Game.rpx");
    gDir.c.magic = USBLDR_COS_MAGIC;
    gDir.c.max_size = 0x40000000; gDir.c.max_codesize = 0x01E80000; gDir.c.codegen_core = 1; gDir.c.codegen_size = 0;
    gDir.c.sdk_version = 21213;
    check("code dir accepted", device(&gDir, sizeof gDir, &gDir, 4), 0);
}
static void checkFile(uint32_t shift, uint32_t pos, uint32_t len) {
    uint32_t bad = 0;
    for (uint32_t i = 0; i < len; i++) {
        uint32_t p = pos + i, s = p < 0x150000 ? 1000 + (p >> shift) : 90000 + ((p - 0x150000) >> shift);
        bad += gOut[i] != disk(s, p & ((1u << shift) - 1));
    }
    check("file content", bad, 0);
}

int prepareEnd(uint32_t *frame);
__asm__(".arm\n.global prepareEnd\nprepareEnd:\n push {r4-r7, lr}\n mov r7, r0\n ldr r3, =0x0501de5f\n bx r3\n.pool\n");
static uint8_t gInfo[0x1400];
static const char *gHostName = "ply.rpx", *gHostName2;
#define HOST_ARGV 0x050B8244 // the addresses in argv are in MCP's own copy
static uint32_t gHostAt = 0x11C, gNoArgv, gArgv1, gInLine;
static TitleInfo *prepare(uint64_t id) {
    static uint32_t frame[0x400];
    TitleInfo *a = (TitleInfo *) gInfo, *b = MCP_TITLE_INFO;
    memset(gInfo, 0, sizeof gInfo);
    a->titleId = id; a->max_size = 0x11; a->sdkVersion = 20910; a->permissions[4].mask = 1; a->max_codesize = 0x22;
    strcpy((char *) a + gHostAt, gHostName);
    if (gInLine) ((char *) a)[gInLine] = '!';
    ((uint32_t *) (gInfo + 0x101C))[0] = gNoArgv ? 0 : HOST_ARGV;
    ((uint32_t *) (gInfo + 0x101C))[1] = gArgv1;
    if (gHostName2) strcpy((char *) a + 0x800, gHostName2);
    memcpy(b, a, sizeof *a);
    frame[2] = (uint32_t) a;
    memset((uint8_t *) frame + 250, 0x5C, 32);
    prepareEnd(frame);
    check("the original copy still happens", gInfo[0x124C + 31], 0x5C);
    return a;
}

// MCP's own code that matches a drive to the title table and looks through its folders, with a made-up SD card
static int fakeStrncmp(const char *a, const char *b, size_t n) { return strncmp(a, b, n); }
static int gMode; // 30: retail, 10 and 20: development
static int fakeMode(void) { return gMode; }
static void *fakeAlloc(u32 h, u32 n) { return iosAlloc(h, n); }
static void fakeFree(u32 h, void *p) { iosFree(h, p); }
static int joined(char *d, uint32_t n, const char *f, const char *a, const char *b) { // "%s%s" and "%s/%s"
    strcpy(d, a);
    if (f[2] == '/') strcat(d, "/");
    strcat(d, b);
    check("path fits", strlen(d) < n, 1);
    return 0;
}
static const char *const kTree[] = {"/vol/storage_ramdisk01/sys/cache/a", "00050000", "0005000f", "readme.txt", NULL,
                                    "/vol/storage_ramdisk01/sys/cache/a/00050000", "55534c44", "desktop.ini", "0000dead", NULL,
                                    "/vol/storage_ramdisk01/sys/cache/a/0005000f", NULL, NULL};
static const char *const *gDirs[8];
static int gDirsOpen;
static int fakeOpenDir(int fsa, const char *path, uint32_t *dir) {
    for (const char *const *t = kTree; *t; t++) {
        if (!strcmp(*t, path)) {
            gDirs[gDirsOpen] = t + 1;
            *dir = (uint32_t) gDirsOpen++;
            return 0;
        }
        while (*t) t++;
    }
    return -1;
}
static int fakeReadDir(int fsa, uint32_t dir, uint32_t *entry) { // flags first (top bit: folder), the name at 100
    const char *name = *gDirs[dir];
    if (!name) return -1;
    gDirs[dir]++;
    memset(entry, 0, 356);
    entry[0] = strchr(name, '.') ? 0 : 0x80000000;
    strcpy((char *) entry + 100, name);
    return 0;
}
static int fakeCloseDir(int fsa, uint32_t dir) { gDirsOpen--; return 0; }
static char gAsked[128];
static int fakeStat(int fsa, const char *path, uint32_t *stat) {
    stat[0] = 0; // a file
    if (strstr(path, "0000dead")) return -1;
    strcpy(gAsked, path);
    return 0;
}
static const TitleSource *gMatch[4];
static int gMatches;
static int matched(void *drive, const TitleSource *t) { gMatch[gMatches++ & 3] = t; return 0; }
static char gFound[4][96];
static int gFoundCount;
static int foundTitle(const char *path, void *context, int level) { // as MCP's own at 0x0502B950: level 0 is a title
    if (level) return ((int (*)(const char *, void *, int)) (0x0502b950 + 1))(path, context, level);
    strcpy(gFound[gFoundCount++ & 3], path);
    return 1;
}
static int match(const char *device, const char *fs, const char *label) {
    static char drive[0x200];
    memset(drive, 0, sizeof drive);
    strcpy(drive + 28, device);
    strcpy(drive + 36, fs);
    strcpy(drive + 172, label);
    gMatches = 0;
    ((int (*)(void *, void *)) (0x0502adac + 1))(drive, matched);
    return gMatches;
}
static void systemFakes(void) {
    jumpThumb(0x05059000, fakeStrncmp);
    jumpThumb(0x05059010, joined);
    jumpThumb(0x05059030, fakeOpenDir);
    jumpThumb(0x05059038, fakeReadDir);
    jumpThumb(0x05059048, fakeStat);
    jumpThumb(0x05059058, fakeCloseDir);
    jumpThumb(0x05059060, fakeFree);
    jumpThumb(0x05059088, fakeAlloc);
    jumpThumb(0x05059090, fakeMode);
}
static void testTitles(int mode) {
    gMode = mode;
    print(mode == 30 ? "titles on the RAM drive, retail console\n" : "titles on the RAM drive, development console\n");
    loadMcp();
    systemFakes();
    check("SD card and RAM drive without the plugin", match("sdcard", "fat", "WIIU") + match("ramdisk", "wfs", ""), 0);
    int up = match("sdcard", "atfs", "UP");
    int usb = match("usb", "wfs", ""), mlc = match("mlc", "wfs", ""), slc = match("slc", "isfs", "");
    check("USB drives have entries", usb > 0, 1);
    static uint8_t before[0x5000];
    memcpy(before, MCP + 0x70000, sizeof before);
    kern_main();
    mcp_main();
    for (uint32_t i = 0; i < sizeof before; i++)
        if (before[i] != MCP[0x70000 + i]) check("only that entry changes", i >= 0x106C && i < 0x10B0, 1);
    check("a FAT card isn't matched", match("sdcard", "fat", "WIIU"), 0);
    check("the RAM drive is", match("ramdisk", "wfs", ""), 1);
    check("it's our entry", (uint32_t) gMatch[0], 0x0507106C);
    check("listed as internal storage, for the menu", strcmp(RAM_TITLES->titleDevice, "mlc"), 0);
    const TitleSource *(*byVolume)(const char *) = (void *) (0x0502ae4c + 1);
    check("system titles are still found", (uint32_t) byVolume("mlcsys"), 0x05070BE8);
    check("internal titles are still found", (uint32_t) byVolume("mlc"), 0x05070C2C);
    check("USB titles are still found", (uint32_t) byVolume("usb"), 0x05070E08);
    check("not before it's formatted", match("ramdisk", "raw", ""), 0);
    check("USB drives as before", match("usb", "wfs", ""), usb);
    check("internal storage as before", match("mlc", "wfs", ""), mlc);
    check("system storage as before", match("slc", "isfs", ""), slc);
    check("update cards as before", match("sdcard", "atfs", "UP"), up);
    check("a FAT USB drive isn't matched", match("usb", "fat", ""), 0);

    const TitleSource *t = RAM_TITLES;
    static uint32_t stop;
    uint32_t context[2] = {(uint32_t) t, 1};
    char root[96] = "/vol/storage_";
    strcat(root, t->volume); strcat(root, "01"); strcat(root, t->titles);
    gFoundCount = 0;
    stop        = 0;
    ((int (*)(const char *, const char *, int, void *, void *, uint32_t *)) (0x0501584c + 1))(root, t->appXml, t->depth, foundTitle, context, &stop);
    check("one title found", gFoundCount, 1);
    check("its folder", strcmp(gFound[0], "/vol/storage_ramdisk01/sys/cache/a/00050000/55534c44"), 0);
    check("its app.xml", strcmp(gAsked, "/vol/storage_ramdisk01/sys/cache/a/00050000/55534c44//code/app.xml"), 0); // MCP does the same for its own titles
    check("folders closed", gDirsOpen, 0);
    check("memory freed", gAllocs, 0);
    check("path fits, with the / that ACP adds", strlen(root) + 18 + 1 <= 54, 1);

    loadMcp();
    systemFakes();
    RAM_TITLES->appTypes = 1;
    memcpy(before, MCP + 0x70000, sizeof before);
    kern_main();
    mcp_main();
    check("unknown table left alone", memcmp(before, MCP + 0x70000, sizeof before), 0);
}

// Writing the title to the card, through the mount call as MCP makes it
static int gMountResult;
static int fakeMount(const char *device, const char *folder, const char *at, uint32_t arg) {
    check("mount: device", strcmp(device, "/dev/ramdisk01"), 0);
    check("mount: no folder", (uint32_t) folder, 0);
    return gMountResult;
}
static int mountIt(void) {
    gWritten = gListedEarly = 0;
    int res = ((int (*)(const char *, const char *, const char *, uint32_t)) RAM_TITLES->mount)("/dev/ramdisk01", NULL, "/vol/storage_ramdisk01", 0);
    check("everything closed", gCardOpen + gOpen, 0);
    check("memory freed", gAllocs, 0);
    check("never half listed", gListedEarly, 0);
    check("all saved", gUnsaved, 0);
    return res;
}
static void checkCard(void) {
    int there = 0;
    for (int i = 0; i < gCardFiles; i++) there += gCard[i].there;
    check("number of files", there, TITLE_FILES);
    for (uint32_t k = 0; k < TITLE_FILES; k++) {
        char path[96] = "/vol/storage_ramdisk01/sys/cache/a/00050000/55534c44/";
        strcat(path, kTitle[k].name);
        int i = cardFind(path);
        check("file is there", i >= 0 && gCard[i].there, 1);
        check("its size", gCard[i].size, kTitle[k].size);
        check("its content", gCard[i].sum, kTitle[k].sum);
    }
}
static int cardFile(const char *end) {
    for (int i = 0; i < gCardFiles; i++) if (strstr(gCard[i].name, end)) return i;
    return 0;
}
static void testWriting(void) {
    print("the title is written to the RAM drive\n");
    strcpy(gFolders[0], "/vol/storage_ramdisk01/sys"); // no room in it; as found on a console
    strcpy(gFolders[1], "/vol/storage_ramdisk01/sys/cache");
    gFolderCount = MCP_FOLDERS;
    strcpy(gQuotaFolder, gFolders[1]);
    gQuota = 102400 * 1024;
    loadMcp();
    kern_main();
    mcp_main();
    jumpThumb(0x05015c7c, fakeMount);
    gWriteLimit = 100000;
    gMountResult = -30;
    check("not mounted", mountIt(), (uint32_t) -30);
    check("nothing written", gWritten, 0);
    gMountResult = 0;
    check("mounted", mountIt(), 0);
    int all = gWritten;
    check("files and folders readable", gReadable, TITLE_FILES + gFolderCount - MCP_FOLDERS);
    checkCard();
    check("second time", mountIt(), 0);
    check("nothing to do", gWritten, 0);
    gCard[cardFile("bootMovie")].there = false;
    mountIt();
    check("a missing file", gWritten, all);
    checkCard();
    gCard[cardFile(".rpx")].size--;
    mountIt();
    check("a short file", gWritten, all);
    checkCard();
    gCard[cardFile("readme")].start[70] ^= 1;
    mountIt();
    check("another build", gWritten, all);
    checkCard();
    for (int limit = 0; limit < all; limit += all / 8) { // the card is full, or the power goes
        gCard[cardFile("readme")].there = false;
        gWriteLimit = limit;
        check("still mounted", mountIt(), 0);
        int i = cardFile("app.xml");
        check("not listed", gCard[i].there, 0);
        gWriteLimit = 100000;
        mountIt();
        check("next time", gWritten, all);
        checkCard();
    }
}

// The checks before a title starts, entered at the instruction before each hooked call and left after it
int enterAt(uint32_t addr, void *arg);
__asm__(".arm\n.global enterAt\nenterAt:\n push {r4-r7, lr}\n mov r4, r1\n mov r5, r1\n mov r6, r1\n bx r0\n");
static int gTmd, gRights;
static int fakeTmd(uint32_t hi, uint32_t lo, uint16_t *out) { *out = 0x1234; return gTmd; }
static int fakeRights(void) { return gRights; }
static int askVersion(uint32_t lo, uint32_t idSize, uint16_t *version) {
    static uint32_t id[2], device, msg[13];
    static char label[10], one;
    id[0] = 0x00050000;
    id[1] = lo;
    Vec v[5] = {{id, idSize}, {&device, 4}, {label, 10}, {&one, 1}, {version, 2}};
    msg[9] = 0x150; msg[10] = 4; msg[11] = 1; msg[12] = (uint32_t) v;
    return enterAt(0x050244cc + 1, msg);
}
static void testChecks(void) {
    print("checks before the title starts\n");
    static const uint32_t before[] = {0x0501d9b2, 0x0501dce4, 0x0501eb2a, 0x05023ede}, after[] = {0x0501d9b8, 0x0501dcea, 0x0501eb30, 0x05023ee4};
    for (int hooked = 0; hooked < 2; hooked++) {
        loadMcp();
        jumpThumb(0x05059000, strncmp);
        jumpThumb(0x0502ee60, fakeTmd);
        jumpThumb(0x05012980, fakeRights);
        for (int i = 0; i < 4; i++) *(volatile uint16_t *) after[i] = 0xBDF0; // return after the call: pop {r4-r7, pc}
        *(volatile uint16_t *) 0x050241de = 0xBDF0;
        if (hooked) kern_main();
        check("titles on", gTitles, hooked);
        gTmd = (int) 0xFFFBFFC3;
        uint16_t version = 0x5555;
        check("version of the loader", askVersion(0x55534C44, 8, &version), hooked ? 0 : 0xFFFBFFC3);
        check("version is 0", version, hooked ? 0 : 0x1234);
        check("another title without title.tmd", askVersion(0x55534C45, 8, &version), 0xFFFBFFC3);
        check("a wrong request", askVersion(0x55534C44, 7, &version), 0xFFFBFFFB);
        gTmd = -5;
        check("another error", askVersion(0x55534C44, 8, &version), (uint32_t) -5);
        gTmd = 0;
        check("a title with title.tmd", askVersion(0x10101010, 8, &version), 0);
        check("its version stays", version, 0x1234);

        gRights = -1; // no ticket
        static uint8_t record[0x100];
        for (int odd = 0; odd < 4; odd++)
            for (int i = 0; i < 4; i++) {
                uint8_t *r = record + odd;
                memset(record, 0, sizeof record);
                memcpy(r, "\0\5\0\0USLD", 8);
                memcpy(r + 84, "mlc", 4);
                check("ticket of the loader", enterAt(before[i] + 1, r), hooked ? 0 : 0xFFFBFFF8);
                r[7] ^= 1;
                check("another title without a ticket", enterAt(before[i] + 1, r), 0xFFFBFFF8);
                memcpy(r + 84, "odd", 4);
                check("a disc", enterAt(before[i] + 1, r), 0);
            }
    }
    // One call that isn't as expected: the title stays off, games go on working
    loadMcp();
    *(volatile uint16_t *) 0x05023ee0 = 0xF000;
    static uint8_t table[0x5000];
    memcpy(table, MCP + 0x70000, sizeof table);
    kern_main();
    mcp_main();
    check("titles off", gTitles, 0);
    check("table left alone", memcmp(table, MCP + 0x70000, sizeof table), 0);
    check("version call left alone", callTarget(0x050244ce), 0x0500f185);
    check("games stay on", gActive, 1);
}

int main(void) {
    // A system that isn't as expected: nothing may change
    loadMcp();
    *(volatile uint16_t *) 0x0501de6a = 0xF03C;
    static uint8_t before[0x40000];
    memcpy(before, MCP, sizeof before);
    kern_main();
    check("unknown system left alone", memcmp(before, MCP, sizeof before), 0);
    mcp_main();
    check("and no device", gThread != NULL, 0);

    loadMcp();
    memcpy(before, MCP, sizeof before);
    kern_main();
    mcp_main();
    check("device thread", gThread != NULL, 1);
    int changed = 0;
    for (uint32_t i = 0; i < sizeof before; i += 2)
        if (*(uint16_t *) (before + i) != *(uint16_t *) (MCP + i)) {
            uint32_t at = 0x05000000 + i;
            changed++;
            bool known  = false;
            static const uint32_t calls[] = {0x0501ccf6, 0x0501de6a, 0x050244ce, 0x0501d9b4, 0x0501dce6, 0x0501eb2c, 0x05023ee0};
            for (int k = 0; k < 7; k++) known |= at == calls[k] || at == calls[k] + 2;
            check("only the seven calls change", known, 1);
        }
    check("something changed", changed >= 2, 1);

    // Without a game: everything goes to the original
    check("unarmed", load("safe.rpx", 0, 0, 7, 0x1000), 1234);
    check("unarmed: original", gOriginals, 1);
    check("unarmed: name", strcmp(gPath, "ORIGINAL:safe.rpx"), 0);
    TitleInfo *t = prepare(0x000500101004C100ull);
    check("unarmed: settings", t->max_size, 0x11);

    uint32_t in[2] = {0xE2, 0}, out[2] = {0};
    check("version", device(in, 4, out, 8), 0);
    check("version magic", out[0], USBLDR_WAFEL_MAGIC);
    check("version, short buffer", device(in, 4, out, 4), IOS_ERROR_INVALID_ARG);
    static uint32_t info[4], part[0x10000 / 4 + 1];
    check("plugin info", device(in, 4, info, 16), 0);
    check("plugin size", info[2], (uint32_t) (gAromaPluginEnd - gAromaPlugin));
    uint32_t at = 0, sum = 0x811C9DC5, get[2] = {0xE3, 0};
    while (at < info[2]) {
        get[1]            = at;
        part[0x10000 / 4] = 0x12345678;
        int n             = device(get, 8, part, 0x10000);
        if (n <= 0) { check("plugin part", (uint32_t) n, 1); break; }
        for (int i = 0; i < n; i++) sum = (sum ^ ((uint8_t *) part)[i]) * 0x01000193;
        check("part stays in its buffer", part[0x10000 / 4], 0x12345678);
        at += (uint32_t) n;
    }
    check("plugin: all of it", at, info[2]);
    check("plugin: checksum", sum, info[3]);
    check("plugin: content", memcmp(gAromaPlugin, "\x7f" "ELF", 4), 0);
    get[1] = info[2];
    check("plugin: at the end", device(get, 8, part, 0x10000), 0);
    get[1] = info[2] + 1;
    check("plugin: past the end", device(get, 8, part, 0x10000), IOS_ERROR_INVALID_ARG);
    get[1] = 0xFFFFFFF0;
    check("plugin: far past the end", device(get, 8, part, 0x10000), IOS_ERROR_INVALID_ARG);
    check("plugin: no offset", device(get, 4, part, 0x10000), IOS_ERROR_INVALID_ARG);
    print("the launch note\n");
    static struct { uint32_t command; char text[USBLDR_LAUNCH_MAX + 1]; } note;
    static char got[USBLDR_LAUNCH_MAX + 8];
    uint32_t take = 0xE5;
    check("no note yet", device(&take, 4, got, USBLDR_LAUNCH_MAX), 0);
    note.command = 0xE4;
    for (uint32_t n = 1; n <= USBLDR_LAUNCH_MAX; n = n < 40 ? n + 1 : n * 2 > USBLDR_LAUNCH_MAX && n < USBLDR_LAUNCH_MAX ? USBLDR_LAUNCH_MAX : n * 2) {
        for (uint32_t i = 0; i < n; i++) note.text[i] = (char) (i * 7 + n);
        memset(got, 0x55, sizeof got);
        check("note accepted", device(&note, 4 + n, NULL, 0), 0);
        check("note: buffer too small", device(&take, 4, got, n - 1), IOS_ERROR_INVALID_ARG);
        check("note: no buffer", device(&take, 4, NULL, 0), IOS_ERROR_INVALID_ARG);
        check("note: length", device(&take, 4, got, USBLDR_LAUNCH_MAX), n);
        check("note: text", memcmp(got, note.text, n), 0);
        check("note: nothing after it", (uint8_t) got[n], 0x55);
        check("note: only once", device(&take, 4, got, USBLDR_LAUNCH_MAX), 0);
    }
    check("note", device(&note, 4 + 10, NULL, 0), 0);
    check("note too long", device(&note, 4 + USBLDR_LAUNCH_MAX + 1, NULL, 0), IOS_ERROR_INVALID_ARG);
    check("note too long: none left", device(&take, 4, got, USBLDR_LAUNCH_MAX), 0);
    check("note", device(&note, 4 + 10, NULL, 0), 0);
    check("note taken back", device(&note, 4, NULL, 0), 0);
    check("note taken back: none left", device(&take, 4, got, USBLDR_LAUNCH_MAX), 0);

    print("a game that starts itself again\n");
    static struct { uint32_t command; char text[USBLDR_ARGS_MAX + 8]; } again;
    again.command = 0xE6;
    strcpy(again.text, "+mp +noa");
    check("again: no game", device(&again, 4 + 9, NULL, 0), IOS_ERROR_INVALID_ARG);
    gHostAt = 0x1C;
    for (uint32_t shift = 9; shift <= 12; shift += 3) {
        sendMap(shift);
        arm(USBLDR_MAP_CODEDIR);
        check("again: note", device(&note, 4 + 10, NULL, 0), 0);
        check("again: not started yet", device(&again, 4 + 9, NULL, 0), IOS_ERROR_INVALID_ARG);
        prepare(0x000500101004C100ull);
        load("Game.rpx", 0, 0, 7, 0x1000);
        check("again: note not taken yet", device(&again, 4 + 9, NULL, 0), IOS_ERROR_INVALID_ARG);
        check("again: note taken", device(&take, 4, got, USBLDR_LAUNCH_MAX), 10);
        for (int round = 0; round < 4; round++) { // it can do so any number of times
            const int none = round == 2, longArgs = round == 3;
            for (int k = 0; k < round; k++) { // asking more than once: the last one counts
                strcpy(again.text, "other options");
                check("again: accepted, but not the last", device(&again, 4 + 14, NULL, 0), 0);
                check("again: a library in between", load("LIB.rpl", 0, 0, 7, 0x1000), 777);
            }
            if (longArgs) memset(again.text, 'x', USBLDR_ARGS_MAX + 1);
            else strcpy(again.text, none ? "" : round ? "swdig" : "+mp +noa");
            check("again: accepted", device(&again, 4 + (longArgs ? USBLDR_ARGS_MAX + 1 : strlen(again.text) + 1), NULL, 0), 0);
            check("again: it can still load a library", load("LIB.rpl", 0, 0, 7, 0x1000), 777);
            t = prepare(0x000500101004C100ull);
            check("again: name", strcmp((char *) t + 0x1C, "Game.rpx"), 0);
            check("again: settings", t->max_codesize, 0x01E80000);
            check("again: first argument", strcmp((char *) t + 0x1C + 9, round == 0 ? "+mp" : round == 1 ? "swdig" : ""), 0);
            check("again: second argument", strcmp((char *) t + 0x1C + 13, round == 0 ? "+noa" : round == 1 ? "g" : ""), 0);
            check("again: number of arguments", ((uint32_t *) ((char *) t + 0x101C))[round == 0 ? 3 : 2], 0);
            check("again: the game", load("Game.rpx", 0, 0, 7, 0x400000), 0x400000);
            checkFile(shift, 0, 0x400000);
            check("again: a library", load("LIB.rpl", 0, 0, 7, 0x1000), 777);
            memset(got, 0, sizeof got);
            check("again: the note is back", device(&take, 4, got, USBLDR_LAUNCH_MAX), 10);
            check("again: the same note", memcmp(got, note.text, 10), 0);
            check("again: only once", device(&take, 4, got, USBLDR_LAUNCH_MAX), 0);
        }
        check("again: next app", load("other.rpx", 0, 0, 7, 0x1000), 1234);
        check("again: disarmed", S.armed, 0);
        check("again: map freed", gAllocs, 0);
        check("again: too late", device(&again, 4 + 9, NULL, 0), IOS_ERROR_INVALID_ARG);
        check("again: no note for the next app", device(&take, 4, got, USBLDR_LAUNCH_MAX), 0);
    }
    gHostAt = 0x11C;

    in[0] = 0x99;
    check("unknown command", device(in, 4, out, 8), IOS_ERROR_INVALID_ARG);

    for (uint32_t shift = 9; shift <= 12; shift += 3) { // 512 and 4096 byte sectors
        print(shift == 9 ? "drive with 512 byte sectors\n" : "drive with 4096 byte sectors\n");
        sendMap(shift);
        arm(USBLDR_MAP_CODEDIR);
        t = prepare(0x000500101004C100ull);
        for (int k = 0; k < 2; k++, t = MCP_TITLE_INFO) {
            check("max_size", t->max_size, 0x40000000);
            check("codesize", t->max_codesize, 0x01E80000);
            check("codegen", t->codegen_core, 1);
            check("sdk", t->sdkVersion, 21213);
            check("program name", strcmp((char *) t + 0x11C, "Game.rpx"), 0);
            check("permissions", (uint32_t) t->permissions[4].mask, 0xFFFFFFFF);
        }
        t = prepare(0x0005001010040100ull);
        check("other app's settings", t->max_size, 0x11);
        check("other app's sdk", t->sdkVersion, 20910);
        check("other app's name", strcmp((char *) t + 0x11C, "ply.rpx"), 0);

        check("menu process", load("men.rpx", 0, 0, 5, 0x1000), 1234);
        check("library before the game", load("Lib.rpl", 0, 0, 7, 0x1000), 1234);
        check("game, part 1", load("safe.rpx", 0, 0, 7, 0x400000), 0x400000);
        check("game: not the original", gOriginals, 0);
        checkFile(shift, 0, 0x400000);
        check("game, part 2", load("safe.rpx", 0x400000, 0, 7, 0x400000), 0x80123);
        checkFile(shift, 0x400000, 0x80123);
        check("library", load("lib.RPL" + 0, 0, 0, 7, 0x1000), 1234); // the loader always asks with .rpl
        check("library", load("LIB.rpl", 0, 0, 7, 0x1000), 777);
        check("library not in the map", load("mvplayer-gui.rpl", 0, 0, 7, 0x1000), 1234);
        check("system library", load("Lib.rpl", 0, 1, 7, 0x1000), 1234);
        check("other process", load("Lib.rpl", 0, 0, 6, 0x1000), 1234);
        gFailReads = 1;
        check("read error", load("Lib.rpl", 0, 0, 7, 0x1000), 1234);
        gFailReads = 0;
        check("next app", load("other.rpx", 0, 0, 7, 0x1000), 1234);
        check("disarmed", S.armed, 0);
        check("map freed", gAllocs, 0);
        check("Daily Log itself", load("safe.rpx", 0, 0, 7, 0x1000), 1234);
        check("Daily Log itself: original", gOriginals, 1);
    }

    print("game code on the SD card\n");
    arm("wiiu/usbloader/cache");
    check("from the SD card", load("ply.rpx", 0, 0, 7, 0x1000), 1234);
    check("SD path", strcmp(gPath, "/vol/storage_iosu_homebrew/wiiu/usbloader/cache/Game.rpx"), 0);
    check("SD card unmounted", gMounted, 0);

    print("the game's program name\n");
    static const struct { const char *host, *second, *game, *want; } kNames[] = {
        {"ply.rpx", NULL, "tenst.rpx", "tenst.rpx"}, {"safe.rpx", NULL, "a.rpx", "a.rpx"}, {"ply.rpx", NULL, "Turbo.rpx", "Turbo.rpx"},
        {"ply.rpx", "ply.rpx", "tenst.rpx", "ply.rpx"}, {"ply.rpx x", NULL, "tenst.rpx", "ply.rpx x"}, {"men.rpx", NULL, "tenst.rpx", "men.rpx"},
        {"ply.rpx", NULL, "", "ply.rpx"}, {"ply.rpx", NULL, "tenst", "ply.rpx"},
    };
    for (int i = 0; i < 8; i++) {
        arm("wiiu/usbloader/cache");
        strcpy(S.dir.rpxName, kNames[i].game);
        gHostName = kNames[i].host; gHostName2 = kNames[i].second;
        t = prepare(0x000500101004C100ull);
        check("name", strcmp((char *) t + 0x11C, kNames[i].want), 0);
        check("name, MCP's copy", strcmp((char *) MCP_TITLE_INFO + 0x11C, kNames[i].want), 0);
        check("title id is left", (uint32_t) t->titleId, 0x1004C100);
        check("settings still set", t->max_size, 0x40000000);
    }
    gHostName = "ply.rpx"; gHostName2 = NULL;
    for (int shift = 9; shift <= 12; shift += 3) { // asked for by its own name; then the libraries, then the next app
        sendMap(shift);
        arm(USBLDR_MAP_CODEDIR);
        check("own name, menu process", load("Game.rpx", 0, 0, 5, 0x1000), 1234);
        check("own name", load(shift == 9 ? "Game.rpx" : "game.rpx", 0, 0, 7, 0x400000), 0x400000);
        checkFile(shift, 0, 0x400000);
        check("own name, part 2", load("Game.rpx", 0x400000, 0, 7, 0x400000), 0x80123);
        check("own name, then a library", load("LIB.rpl", 0, 0, 7, 0x1000), 777);
        check("next app", load("ply.rpx", 0, 0, 7, 0x1000), 1234);
        check("disarmed", S.armed, 0);
        check("map freed", gAllocs, 0);
        check("own name, not armed", load("Game.rpx", 0, 0, 7, 0x1000), 1234);
    }

    print("the game's arguments\n");
    static struct { uint32_t command; USBLDRCodeDirInfo d; USBLDRCosValues c; char args[USBLDR_ARGS_MAX + 8]; } line;
    const uint32_t argsAt = __builtin_offsetof(__typeof__(line), args);
    static char many62[256], many61[256], longest[USBLDR_ARGS_MAX];
    for (int i = 0; i < 61; i++) strcat(many61, i ? " b" : "b"); // with the name: 62 parts
    strcpy(many62, many61); strcat(many62, " b");                // one too many
    memset(longest, 'x', USBLDR_ARGS_MAX - 1);
    static const struct { const char *args; int parts; } kArgs[] = {
        {"JD4.BF /cpp /binload/fe", 4}, {"a", 2}, {"", 1}, {"a b c", 4}, {"-dir my?folder x", 4}, {many61, 62}, {many62, 1}, {longest, 2},
    };
    gHostAt = 0x1C;
    for (int i = 0; i < 8; i++) {
        for (int how = 0; how < 8; how++) { // 0: as on the console; the rest: something's different
            arm("wiiu/usbloader/cache");
            memcpy(&line, &gDir, argsAt);
            line.command = 0xE0;
            uint32_t n   = strlen(kArgs[i].args) + 1;
            memcpy(line.args, kArgs[i].args, n);
            strcpy(line.d.rpxName, "LyN-Standalone_rt.rpx");
            if (how == 1) line.c.magic = 0;            // no values from cos.xml
            if (how == 2) n = USBLDR_ARGS_MAX + 1;     // too long to accept
            gNoArgv  = how == 3;                       // the table isn't as expected
            gArgv1   = how == 4 ? 0x050B9000 : 0;      // the host has arguments
            gInLine  = how == 5 ? 0x1C + 22 : 0;       // other text right after the name
            gHostAt  = how == 6 ? 0x11C : 0x1C;        // the name is elsewhere
            gHostName = how == 7 ? "safe.rpx" : "ply.rpx";
            check("arguments accepted", device(&line, argsAt + n, NULL, 0), 0);
            int parts = how >= 2 && how <= 6 ? 1 : kArgs[i].parts;
            t = prepare(0x000500101004C100ull);
            for (int k = 0; k < 2; k++, t = MCP_TITLE_INFO) {
                char *l        = (char *) t + 0x1C;
                uint32_t *argv = (uint32_t *) (l + 0x1000);
                check("start line: name", strcmp((char *) t + gHostAt, "LyN-Standalone_rt.rpx"), 0);
                check("start line: settings", t->max_codesize, how == 1 ? 0x04000000 : 0x01E80000);
                check("start line: first address", argv[0], gNoArgv ? 0 : HOST_ARGV);
                if (how == 4) check("start line: host's argument is left", argv[1], gArgv1);
                if (how == 5) check("start line: other text is left", l[22], '!');
                if (how == 6) check("start line: line is left", l[0], 0);
                const char *a = kArgs[i].args; // what MCP itself would make of the line
                for (int p = 1; p < 64; p++) {
                    if (p >= parts) { if (how != 4 || p > 1) check("start line: no more parts", argv[p], 0); continue; }
                    char part[USBLDR_ARGS_MAX];
                    uint32_t m = 0;
                    for (; *a && *a != ' '; a++) part[m++] = *a == '?' ? ' ' : *a;
                    part[m] = 0;
                    if (*a) a++;
                    check("start line: address in the line", argv[p] - argv[0] < 0x1000, 1);
                    check("start line: part", strcmp(l + ((argv[p] - argv[0]) & 0xFFF), part), 0);
                }
                if (parts > 1) {
                    uint32_t end = 22 + strlen(kArgs[i].args), dirty = 0;
                    for (uint32_t q = end; q < 0x1000; q++) dirty += l[q] != 0;
                    check("start line: nothing after it", dirty, 0);
                }
            }
            check("the game by its name", load("LyN-Standalone_rt.rpx", 0, 0, 7, 0x1000), 1234);
            check("the game by its name: path", strcmp(gPath, "/vol/storage_iosu_homebrew/wiiu/usbloader/cache/LyN-Standalone_rt.rpx"), 0);
        }
        gNoArgv = 0; gArgv1 = 0; gInLine = 0; gHostAt = 0x1C; gHostName = "ply.rpx";
        arm("wiiu/usbloader/cache"); // the next game has none
        t = prepare(0x000500101004C100ull);
        check("arguments are gone", strcmp((char *) t + 0x1C, "Game.rpx"), 0);
        check("arguments are gone: table", ((uint32_t *) ((char *) t + 0x101C))[1], 0);
    }
    t = prepare(0x0005001010040100ull);
    check("other app's start line", strcmp((char *) t + 0x1C, "ply.rpx"), 0);
    gHostAt = 0x11C;

    print("a game with many code files\n");
    static struct { uint32_t command; USBLDRMapHeader h; uint8_t rest[128 * sizeof(USBLDRMapFile) + 512 * sizeof(USBLDRMapExtent)]; } many;
    static uint32_t manyOut[129];
    check("largest map fits", sizeof many - 4 <= 0x4000, 1);
    for (uint32_t shift = 9; shift <= 12; shift += 3)
        for (uint32_t n = 94; n <= 128; n += 34) {
            memset(&many, 0, sizeof many);
            many.command = 0xE1;
            many.h = (USBLDRMapHeader){USBLDR_MAP_MAGIC, 1u << shift, n, n, "/dev/usb01"};
            USBLDRMapFile *f   = (USBLDRMapFile *) many.rest;
            USBLDRMapExtent *e = (USBLDRMapExtent *) (f + n);
            for (uint32_t i = 0; i < n; i++) {
                strcpy(f[i].name, "Lib000.rpl");
                f[i].name[3] += i / 100; f[i].name[4] += i / 10 % 10; f[i].name[5] += i % 10;
                f[i].size = 700 + i; f[i].firstExtent = i; f[i].extentCount = 1;
                e[i] = (USBLDRMapExtent){0, 6000 + i * 8, 8};
            }
            strcpy(f[n / 2].name, "Game.rpx");
            uint32_t size = 4 + sizeof many.h + n * (sizeof *f + sizeof *e);
            check("many files accepted", device(&many, size, manyOut, 4 + 4 * n), 0);
            check("many files: magic", manyOut[0], USBLDR_MAP_MAGIC);
            arm(USBLDR_MAP_CODEDIR);
            check("many files: the game", load("Game.rpx", 0, 0, 7, 0x1000), 700 + n / 2);
            for (uint32_t i = 0; i < n; i++) {
                if (i == n / 2) continue;
                char name[16];
                strcpy(name, f[i].name);
                check("many files: a library", load(name, 0, 0, 7, 0x1000), 700 + i);
                uint32_t bad = 0;
                for (uint32_t b = 0; b < 700 + i; b++) bad += gOut[b] != disk(6000 + i * 8 + (b >> shift), b & ((1u << shift) - 1));
                check("many files: content", bad, 0);
            }
            check("many files: next app", load("other.rpx", 0, 0, 7, 0x1000), 1234);
            check("many files: map freed", gAllocs, 0);
        }

    print("broken maps\n");
    uint32_t seed = 1;
    for (int i = 0; i < 3000; i++) {
        uint32_t reply[3];
        sendMap(9);
        for (int k = 0; k < 3; k++) {
            seed = seed * 1103515245 + 12345;
            ((uint32_t *) &gMap)[1 + (seed >> 8) % (sizeof gMap / 4 - 1)] ^= 1u << (seed >> 27);
        }
        memset(&gMap.h.device, 0, 16);
        strcpy(gMap.h.device, "/dev/usb01");
        device(&gMap, sizeof gMap - (seed >> 5 & 60), reply, sizeof reply);
    }
    testTitles(30);
    testTitles(20);
    testChecks();
    testWriting();
    print("checks"); number((uint32_t) gChecks); print(", failed"); number((uint32_t) gFails); print("\n");
    semi(0x18, (void *) 0x20026);
    while (1);
}
