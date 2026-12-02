/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "sha256.h"

static const u32 K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static u32 be(u32 le)
{
    return __builtin_bswap32(le);
}

static void block(u32 *h, const volatile u32 *in)
{
    u32 w[64], a, b, c, d, e, f, g, hh, i, t1, t2;
    for (i = 0; i < 16; i++)
        w[i] = be(in[i]);
    for (i = 16; i < 64; i++) {
        u32 s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        u32 s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
    for (i = 0; i < 64; i++) {
        t1 = hh + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void sha256_init(struct sha256 *c)
{
    static const u32 iv[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
    };
    u32 i;
    for (i = 0; i < 8; i++)
        c->h[i] = iv[i];
    c->len_lo = c->len_hi = c->fill = 0;
}

static void add_len(struct sha256 *c, u32 n)
{
    u32 lo = c->len_lo + n;
    if (lo < c->len_lo)
        c->len_hi++;
    c->len_lo = lo;
}

void sha256_update(struct sha256 *c, const void *data, u32 len)
{
    const volatile u32 *p = (const volatile u32 *)data;
    u32 words = len / 4, i;
    add_len(c, words * 4);
    for (i = 0; i < words; i++) {
        if (c->fill == 0 && words - i >= 16) {
            block(c->h, p + i);
            i += 15;
            continue;
        }
        c->buf[c->fill++] = p[i];
        if (c->fill == 16) {
            block(c->h, c->buf);
            c->fill = 0;
        }
    }
    if (len & 3) {
        u32 tail = p[words], keep = len & 3;
        tail &= (1u << (keep * 8)) - 1u;
        add_len(c, keep);
        c->buf[c->fill] = tail;
        c->fill |= keep << 8;
    }
}

void sha256_final(struct sha256 *c, u8 out[32])
{
    u32 fill = c->fill & 0xffu, keep = c->fill >> 8, i;
    u32 bits_hi = (c->len_hi << 3) | (c->len_lo >> 29), bits_lo = c->len_lo << 3;
    if (keep)
        c->buf[fill] |= 0x80u << (keep * 8);
    else
        c->buf[fill] = 0x80u;
    fill++;
    if (fill > 14) {
        while (fill < 16)
            c->buf[fill++] = 0;
        block(c->h, c->buf);
        fill = 0;
    }
    while (fill < 14)
        c->buf[fill++] = 0;
    c->buf[14] = be(bits_hi);
    c->buf[15] = be(bits_lo);
    block(c->h, c->buf);
    for (i = 0; i < 8; i++) {
        out[i * 4] = (u8)(c->h[i] >> 24);
        out[i * 4 + 1] = (u8)(c->h[i] >> 16);
        out[i * 4 + 2] = (u8)(c->h[i] >> 8);
        out[i * 4 + 3] = (u8)c->h[i];
    }
}
