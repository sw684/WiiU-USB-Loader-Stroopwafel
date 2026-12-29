// A small big endian ARMv5TE interpreter (ARM and Thumb) that runs test.bin on a PC. It stops at anything it doesn't know.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define SIZE 0x08000000u
static uint8_t *M;
static uint32_t R[16];
static int N, Z, C, V, T;
static uint32_t cur;
static void stop(const char *why, uint32_t v) {
    fflush(stdout);
    fprintf(stderr, "\nSTOPPED: %s %08X at %08X (%s) lr %08X\n", why, v, cur, T ? "Thumb" : "ARM", R[14]);
    exit(3);
}
static uint32_t rd(uint32_t a, int n) {
    if (a > SIZE - 4) stop("read from", a);
    if (a % n) stop("unaligned read from", a);
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v = v << 8 | M[a + i];
    return v;
}
static void wr(uint32_t a, uint32_t v, int n) {
    if (a == 0x101f1000) { putchar(v); return; }
    if (a > SIZE - 4) stop("write to", a);
    if (a % n) stop("unaligned write to", a);
    for (int i = n - 1; i >= 0; i--, v >>= 8) M[a + i] = (uint8_t) v;
}
static void nz(uint32_t v) { N = v >> 31; Z = !v; }
static uint32_t adc(uint32_t a, uint32_t b, int c, int s) {
    uint64_t u = (uint64_t) a + b + c;
    uint32_t r = (uint32_t) u;
    if (s) { nz(r); C = u >> 32 & 1; V = (~(a ^ b) & (a ^ r)) >> 31; }
    return r;
}
static uint32_t shift(uint32_t v, int type, uint32_t n, int imm, int *c) { // imm: 0 means 32 or rrx
    if (imm && !n) {
        if (type == 0) return v;
        if (type == 3) { int o = v & 1; v = v >> 1 | (uint32_t) *c << 31; *c = o; return v; }
        n = 32;
    }
    if (!n) return v;
    switch (type) {
        case 0: *c = n > 32 ? 0 : v >> (32 - n) & 1; return n > 31 ? 0 : v << n;
        case 1: *c = n > 32 ? 0 : v >> (n - 1) & 1; return n > 31 ? 0 : v >> n;
        case 2: if (n > 31) { *c = v >> 31; return (uint32_t) ((int32_t) v >> 31); } *c = v >> (n - 1) & 1; return (uint32_t) ((int32_t) v >> n);
        default: n &= 31; if (n) v = v >> n | v << (32 - n); *c = v >> 31; return v;
    }
}
static int cond(int c) {
    int r;
    switch (c >> 1) {
        case 0: r = Z; break; case 1: r = C; break; case 2: r = N; break; case 3: r = V; break;
        case 4: r = C && !Z; break; case 5: r = N == V; break; case 6: r = !Z && N == V; break;
        default: return 1;
    }
    return r ^ (c & 1);
}
static uint32_t next;
static void jump(uint32_t a) { T = a & 1; next = a & ~1u; if (!T && a & 2) stop("jump to", a); }
static uint32_t alu(int op, uint32_t a, uint32_t b, int s, int sc, int *write) {
    uint32_t r;
    *write = op < 8 || op > 11;
    switch (op) {
        case 0: case 8: r = a & b; break; case 1: case 9: r = a ^ b; break;
        case 2: case 10: return adc(a, ~b, 1, s); case 3: return adc(b, ~a, 1, s);
        case 4: case 11: return adc(a, b, 0, s); case 5: return adc(a, b, C, s);
        case 6: return adc(a, ~b, C, s); case 7: return adc(b, ~a, C, s);
        case 12: r = a | b; break; case 13: r = b; break; case 14: r = a & ~b; break; default: r = ~b;
    }
    if (s) { nz(r); C = sc; }
    return r;
}
static void arm(uint32_t i) {
    uint32_t pc = cur + 8;
#define G(n) ((n) == 15 ? pc : R[n])
    int rn = i >> 16 & 15, d = i >> 12 & 15, m = i & 15, s = i >> 20 & 1;
    if (i >> 28 == 15) {
        if ((i & 0xFE000000) == 0xFA000000) { R[14] = cur + 4; jump((pc + (uint32_t) ((int32_t) (i << 8) >> 6) + (i >> 23 & 2)) | 1); return; }
        if ((i & 0xFD70F000) == 0xF550F000) return; // pld
        stop("unknown", i);
    }
    if (!cond(i >> 28)) return;
    if ((i & 0x0FFFFFF0) == 0x012FFF10) { jump(G(m)); return; }
    if ((i & 0x0FFFFFF0) == 0x012FFF30) { uint32_t t = G(m); R[14] = cur + 4; jump(t); return; }
    if ((i & 0x0FFF0FF0) == 0x016F0F10) { uint32_t v = R[m], n = 0; while (n < 32 && !(v >> 31)) v <<= 1, n++; R[d] = n; return; }
    if ((i & 0x0FC000F0) == 0x00000090) { // mul, mla
        uint32_t r = R[m] * R[i >> 8 & 15] + (i >> 21 & 1 ? R[d] : 0);
        R[rn] = r;
        if (s) nz(r);
        return;
    }
    if ((i & 0x0F8000F0) == 0x00800090) { // long
        uint64_t r = i >> 22 & 1 ? (uint64_t) ((int64_t) (int32_t) R[m] * (int32_t) R[i >> 8 & 15]) : (uint64_t) R[m] * R[i >> 8 & 15];
        if (i >> 21 & 1) r += (uint64_t) R[rn] << 32 | R[d];
        R[d] = (uint32_t) r; R[rn] = (uint32_t) (r >> 32);
        if (s) { N = r >> 63; Z = !r; }
        return;
    }
    if ((i & 0x0E000090) == 0x00000090 && (i & 0x60)) { // halfwords, signed, doubles
        uint32_t off = i >> 22 & 1 ? (i >> 4 & 0xF0) | m : R[m], a = G(rn), b = i >> 23 & 1 ? a + off : a - off, at = i >> 24 & 1 ? b : a;
        int op = i >> 5 & 3;
        if (!(i >> 24 & 1) || i >> 21 & 1) R[rn] = b;
        if (s) R[d] = op == 1 ? rd(at, 2) : op == 2 ? (uint32_t) (int8_t) rd(at, 1) : (uint32_t) (int16_t) rd(at, 2);
        else if (op == 1) wr(at, R[d], 2);
        else if (op == 2) { uint32_t x = rd(at, 4), y = rd(at + 4, 4); R[d] = x; R[d + 1] = y; }
        else { wr(at, R[d], 4); wr(at + 4, R[d + 1], 4); }
        return;
    }
    switch (i >> 25 & 7) {
        case 0: case 1: {
            int op = i >> 21 & 15, sc = C, w;
            if (!s && op >= 8 && op <= 11) stop("unknown", i);
            uint32_t a = G(rn), b;
            if (i >> 25 & 1) { uint32_t n = i >> 7 & 30; b = i & 255; if (n) { b = b >> n | b << (32 - n); sc = b >> 31; } }
            else if (i & 16) { if (m == 15 || rn == 15) stop("unknown", i); b = shift(R[m], i >> 5 & 3, R[i >> 8 & 15] & 255, 0, &sc); }
            else b = shift(G(m), i >> 5 & 3, i >> 7 & 31, 1, &sc);
            uint32_t r = alu(op, a, b, s, sc, &w);
            if (!w) return;
            if (d == 15) { if (s) stop("unknown", i); next = r & ~3u; } else R[d] = r;
            return;
        }
        case 3: if (i & 16) stop("unknown", i); // fall through
        case 2: {
            int c = C;
            uint32_t off = i >> 25 & 1 ? shift(R[m], i >> 5 & 3, i >> 7 & 31, 1, &c) : i & 0xFFF;
            uint32_t a = G(rn), b = i >> 23 & 1 ? a + off : a - off, at = i >> 24 & 1 ? b : a, v = d == 15 ? pc + 4 : R[d];
            int n = i >> 22 & 1 ? 1 : 4;
            if (s) v = rd(at, n); else wr(at, v, n);
            if (!(i >> 24 & 1) || i >> 21 & 1) R[rn] = b;
            if (s) { if (d == 15) jump(v); else R[d] = v; }
            return;
        }
        case 4: {
            int count = 0, up = i >> 23 & 1;
            if (i >> 22 & 1 || !(i & 0xFFFF)) stop("unknown", i);
            for (int k = 0; k < 16; k++) count += i >> k & 1;
            uint32_t a = R[rn], at = up ? a : a - 4 * count, end = up ? a + 4 * count : at;
            if ((i >> 24 & 1) == (uint32_t) up) at += 4;
            uint32_t vals[16];
            for (int k = 0; k < 16; k++) if (i >> k & 1) { if (s) vals[k] = rd(at, 4); else wr(at, k == 15 ? pc + 4 : R[k], 4); at += 4; }
            if (i >> 21 & 1) R[rn] = end;
            if (s) for (int k = 0; k < 16; k++) if (i >> k & 1) { if (k == 15) jump(vals[k]); else R[k] = vals[k]; }
            return;
        }
        case 5: if (i >> 24 & 1) R[14] = cur + 4; next = pc + (uint32_t) ((int32_t) (i << 8) >> 6); return;
        default:
            if ((i & 0x0FFFFFFF) == 0x0F123456 && R[0] == 0x18) { fflush(stdout); exit(R[1] == 0x20026 ? 0 : 1); }
            stop("unknown", i);
    }
}
static void thumb(uint32_t i) {
    uint32_t pc = cur + 4, a, r;
    int d = i & 7, s = i >> 3 & 7, n = i >> 6 & 7, b = i >> 8 & 7, sc = C, w;
#undef G
#define G(k) ((k) == 15 ? pc : R[k])
    switch (i >> 12) {
        case 0: case 1:
            if ((i >> 11 & 3) != 3) { R[d] = shift(R[s], i >> 11 & 3, i >> 6 & 31, 1, &sc); nz(R[d]); C = sc; return; }
            a = i >> 10 & 1 ? (uint32_t) n : R[n];
            R[d] = i >> 9 & 1 ? adc(R[s], ~a, 1, 1) : adc(R[s], a, 0, 1);
            return;
        case 2: case 3:
            switch (i >> 11 & 3) {
                case 0: R[b] = i & 255; nz(R[b]); return;
                case 1: adc(R[b], ~(i & 255), 1, 1); return;
                case 2: R[b] = adc(R[b], i & 255, 0, 1); return;
                default: R[b] = adc(R[b], ~(i & 255), 1, 1); return;
            }
        case 4:
            if (i >> 11 & 1) { R[b] = rd((pc & ~3u) + 4 * (i & 255), 4); return; }
            if (i >> 10 & 1) {
                int hd = d | (i >> 4 & 8), hs = i >> 3 & 15;
                switch (i >> 8 & 3) {
                    case 0: r = G(hd) + G(hs); if (hd == 15) next = r & ~1u; else R[hd] = r; return;
                    case 1: adc(G(hd), ~G(hs), 1, 1); return;
                    case 2: r = G(hs); if (hd == 15) next = r & ~1u; else R[hd] = r; return;
                    default: r = G(hs); if (i >> 7 & 1) R[14] = (cur + 2) | 1; jump(r); return;
                }
            }
            switch (i >> 6 & 15) {
                case 2: case 3: case 4: case 7: {
                    static const int type[] = {0, 0, 0, 1, 2, 0, 0, 3};
                    R[d] = shift(R[d], type[i >> 6 & 15], R[s] & 255, 0, &sc); nz(R[d]); C = sc; return;
                }
                case 9: R[d] = adc(0, ~R[s], 1, 1); return;
                case 13: R[d] *= R[s]; nz(R[d]); return;
                default: r = alu(i >> 6 & 15, R[d], R[s], 1, C, &w); if (w) R[d] = r; return;
            }
        case 5:
            a = R[s] + R[n];
            switch (i >> 9 & 7) {
                case 0: wr(a, R[d], 4); return; case 1: wr(a, R[d], 2); return; case 2: wr(a, R[d], 1); return;
                case 3: R[d] = (uint32_t) (int8_t) rd(a, 1); return; case 4: R[d] = rd(a, 4); return;
                case 5: R[d] = rd(a, 2); return; case 6: R[d] = rd(a, 1); return; default: R[d] = (uint32_t) (int16_t) rd(a, 2); return;
            }
        case 6: a = R[s] + 4 * (i >> 6 & 31); if (i >> 11 & 1) R[d] = rd(a, 4); else wr(a, R[d], 4); return;
        case 7: a = R[s] + (i >> 6 & 31); if (i >> 11 & 1) R[d] = rd(a, 1); else wr(a, R[d], 1); return;
        case 8: a = R[s] + 2 * (i >> 6 & 31); if (i >> 11 & 1) R[d] = rd(a, 2); else wr(a, R[d], 2); return;
        case 9: a = R[13] + 4 * (i & 255); if (i >> 11 & 1) R[b] = rd(a, 4); else wr(a, R[b], 4); return;
        case 10: R[b] = (i >> 11 & 1 ? R[13] : pc & ~3u) + 4 * (i & 255); return;
        case 11:
            if ((i & 0xF00) == 0) { R[13] += (i & 128 ? -1 : 1) * 4 * (int) (i & 127); return; }
            if ((i & 0x600) != 0x400) stop("unknown", i);
            if (i >> 11 & 1) {
                for (int k = 0; k < 8; k++) if (i >> k & 1) { R[k] = rd(R[13], 4); R[13] += 4; }
                if (i >> 8 & 1) { a = rd(R[13], 4); R[13] += 4; jump(a); }
            } else {
                if (i >> 8 & 1) wr(R[13] -= 4, R[14], 4);
                for (int k = 7; k >= 0; k--) if (i >> k & 1) wr(R[13] -= 4, R[k], 4);
            }
            return;
        case 12:
            a = R[b];
            for (int k = 0; k < 8; k++) if (i >> k & 1) { if (i >> 11 & 1) R[k] = rd(a, 4); else wr(a, R[k], 4); a += 4; }
            if (!(i >> 11 & 1) || !(i >> b & 1)) R[b] = a;
            return;
        case 13: if (b + (i >> 8 & 8) >= 14) stop("unknown", i); if (cond(i >> 8 & 15)) next = pc + 2 * (int8_t) i; return;
        case 14: if (i >> 11 & 1) { r = R[14] + 2 * (i & 0x7FF); R[14] = (cur + 2) | 1; T = 0; next = r & ~3u; return; }
            next = pc + (uint32_t) ((int32_t) (i << 21) >> 20); return;
        default:
            if (i >> 11 & 1) { r = R[14] + 2 * (i & 0x7FF); R[14] = (cur + 2) | 1; next = r & ~1u; }
            else R[14] = pc + (uint32_t) ((int32_t) (i << 21) >> 9);
    }
}
int main(int argc, char **argv) {
    uint32_t base = (uint32_t) strtoul(argv[2], NULL, 16);
    FILE *f = fopen(argv[1], "rb");
    M = calloc(1, SIZE);
    if (argc < 3 || !f || !M || !fread(M + base, 1, SIZE - base, f)) return 2;
    next = base;
    for (uint64_t n = 0; n < 20000000000ull; n++) {
        cur  = next;
        next = cur + (T ? 2 : 4);
        if (T) thumb(rd(cur, 2)); else arm(rd(cur, 4));
    }
    stop("too long", 0);
}
