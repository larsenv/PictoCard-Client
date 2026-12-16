#pragma once
#include <nds.h>

/* Proof of work for PictoCard's anti-spam challenges: find a nonce so that SHA-256(challenge ":" nonce) starts
 * with `bits` zero bits. It runs in slices so the screen keeps moving while the DS works. */
typedef struct {
    u32 mid[8];          /* state after the fixed prefix (the "midstate") */
    u8 prefix[512];
    int done, tail;      /* prefix bytes already hashed, bytes left for the last block */
    int full, flen;
    char filler[64];
    int bits;
    u32 n;               /* attempts so far */
    u8 block[64];        /* the last block: tail of the prefix, the counter's digits, padding */
    char digits[8];      /* the counter in base 36, most significant digit first */
    int ndig;
    double expected;
    int progress;        /* 0..100 */
    char nonce[40];
} pow_t;

/* 0 on success, -1 when the challenge can't be used */
int pow_begin(pow_t *p, const char *challenge, int bits);
/* try up to `attempts` nonces: 1 when solved (p->nonce), 0 to call again, -1 when the search ran dry */
int pow_step(pow_t *p, int attempts);
