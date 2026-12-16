/* The fixed prefix is hashed once. A few filler characters are added to the nonce when needed so the part that
 * changes always starts a new 64-byte block; every attempt is then a single compression. Same search as the other
 * PictoCard clients (3ds/source/pow.c), so the server accepts it the same way. */
#include <string.h>
#include <stdio.h>
#include "pow.h"

static const DTCM_DATA u32 K[64] = {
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

/* In the ARM9's fast instruction memory, with the round constants in its fast data memory: this loop is the
 * whole cost of the search */
static ITCM_CODE void compress(u32 *state, const u8 *block)
{
    u32 w[16];
    for (int i = 0; i < 16; i++)
        w[i] = (u32)block[i * 4] << 24 | block[i * 4 + 1] << 16 | block[i * 4 + 2] << 8 | block[i * 4 + 3];
    u32 a = state[0], b = state[1], c = state[2], d = state[3];
    u32 e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; i++) {
        u32 wi;
        if (i < 16) wi = w[i];
        else {
            u32 w15 = w[(i + 1) & 15], w2 = w[(i + 14) & 15];
            u32 s0 = ROR(w15, 7) ^ ROR(w15, 18) ^ (w15 >> 3);
            u32 s1 = ROR(w2, 17) ^ ROR(w2, 19) ^ (w2 >> 10);
            wi = w[i & 15] += s0 + w[(i + 9) & 15] + s1;
        }
        u32 t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + wi;
        u32 t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

static int zero_bits(const u32 *state)
{
    int bits = 0;
    for (int i = 0; i < 8; i++) {
        if (!state[i]) {
            bits += 32;
            continue;
        }
        return bits + __builtin_clz(state[i]);
    }
    return bits;
}

/* the counter's digits, 0x80 and the message length go into the last block */
static void set_block(pow_t *p)
{
    for (int i = 0; i < p->ndig; i++) p->block[p->tail + i] = (u8)p->digits[i];
    p->block[p->tail + p->ndig] = 0x80;
    for (int i = p->tail + p->ndig + 1; i < 56; i++) p->block[i] = 0;
    u64 total_bits = (u64)(p->full + p->ndig) * 8;
    for (int i = 0; i < 8; i++) p->block[63 - i] = (u8)(total_bits >> (i * 8));
}

int pow_begin(pow_t *p, const char *challenge, int bits)
{
    static const u32 IV[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                               0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    /* More bits than the search can reach would only spin for hours with no way out. */
    if (bits < 0 || bits > 30) return -1;
    memset(p, 0, sizeof *p);
    int plen = snprintf((char *)p->prefix, sizeof p->prefix, "%s:", challenge);
    if (plen <= 0 || plen >= (int)sizeof p->prefix - 64) return -1;
    int rem = plen % 64;
    if (rem > 64 - 9 - 7) p->flen = 64 - rem;
    for (int i = 0; i < p->flen; i++) p->filler[i] = 'p';
    memcpy(p->prefix + plen, p->filler, p->flen);
    p->full = plen + p->flen; /* a multiple of 64 when flen > 0 */
    memcpy(p->mid, IV, sizeof p->mid);
    for (; p->done + 64 <= p->full; p->done += 64) compress(p->mid, p->prefix + p->done);
    p->tail = p->full - p->done; /* bytes of prefix left for the last block (0..48) */
    memcpy(p->block, p->prefix + p->done, p->tail);
    p->digits[0] = '0';
    p->ndig = 1;
    set_block(p);
    p->bits = bits;
    p->expected = 1;
    for (int i = 0; i < bits; i++) p->expected *= 2;
    return 0;
}

int pow_step(pow_t *p, int attempts)
{
    for (; attempts > 0; attempts--, p->n++) {
        u32 st[8];
        memcpy(st, p->mid, sizeof st);
        compress(st, p->block);
        if (zero_bits(st) >= p->bits) {
            memcpy(p->nonce, p->filler, p->flen);
            memcpy(p->nonce + p->flen, p->digits, p->ndig);
            p->nonce[p->flen + p->ndig] = 0;
            p->progress = 100;
            return 1;
        }
        /* the next counter: add one in base 36 */
        int i = p->ndig - 1;
        for (; i >= 0; i--) {
            char *d = &p->digits[i];
            if (*d == '9') {
                *d = 'a';
                break;
            }
            if (*d == 'z') {
                *d = '0';
                continue;
            }
            (*d)++;
            break;
        }
        if (i < 0) { /* every digit wrapped: one more digit, 1000... */
            if (p->ndig >= 6) return -1;
            p->ndig++;
            p->digits[0] = '1';
            for (int k = 1; k < p->ndig; k++) p->digits[k] = '0';
            set_block(p);
        } else {
            for (int k = i; k < p->ndig; k++) p->block[p->tail + k] = (u8)p->digits[k];
        }
    }
    int pct = (int)(p->n / p->expected * 63);
    p->progress = pct > 99 ? 99 : pct;
    return 0;
}
