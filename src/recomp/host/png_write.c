/*
 * png_write.c - dependency-free PNG encoder (see png_write.h).
 *
 * One IDAT chunk holding a single fixed-Huffman deflate block.  Matches come
 * from a small LZ77 hash chain, which is enough to shrink the flat and
 * dithered 16-colour guest frames well below their BMP size.
 */
#include "png_write.h"

#include <stdlib.h>
#include <string.h>

#define WINDOW_SIZE 32768u
#define HASH_BITS 15
#define HASH_SIZE (1u << HASH_BITS)
#define MIN_MATCH 3u
#define MAX_MATCH 258u
#define MAX_CHAIN 32

typedef struct BitWriter {
    uint8_t *p;
    size_t n;
    uint32_t acc;
    int bits;
} BitWriter;

/* Append up to 16 bits, least significant bit first. */
static void put_bits(BitWriter *bw, uint32_t v, int count)
{
    bw->acc |= v << bw->bits;
    bw->bits += count;
    while (bw->bits >= 8) {
        bw->p[bw->n++] = (uint8_t)(bw->acc & 0xFF);
        bw->acc >>= 8;
        bw->bits -= 8;
    }
}

/* Huffman codes are stored most significant bit first. */
static void put_code(BitWriter *bw, uint32_t code, int count)
{
    uint32_t r = 0;
    for (int i = 0; i < count; i++)
        r |= ((code >> i) & 1u) << (count - 1 - i);
    put_bits(bw, r, count);
}

/* Fixed literal/length alphabet, RFC 1951 section 3.2.6. */
static void put_symbol(BitWriter *bw, unsigned sym)
{
    if (sym < 144) put_code(bw, 0x30 + sym, 8);
    else if (sym < 256) put_code(bw, 0x190 + (sym - 144), 9);
    else if (sym < 280) put_code(bw, sym - 256, 7);
    else put_code(bw, 0xC0 + (sym - 280), 8);
}

static const uint16_t len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const uint8_t len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const uint16_t dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
    8193, 12289, 16385, 24577
};
static const uint8_t dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

static void put_match(BitWriter *bw, unsigned len, unsigned dist)
{
    int i = 28;
    while (len_base[i] > len) i--;
    put_symbol(bw, 257u + (unsigned)i);
    put_bits(bw, len - len_base[i], len_extra[i]);
    i = 29;
    while (dist_base[i] > dist) i--;
    put_code(bw, (uint32_t)i, 5);
    put_bits(bw, dist - dist_base[i], dist_extra[i]);
}

static unsigned hash3(const uint8_t *p)
{
    uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
    return (unsigned)((v * 2654435761u) >> (32 - HASH_BITS));
}

static uint32_t adler32_of(const uint8_t *p, size_t n)
{
    uint32_t a = 1, b = 0;
    while (n) {
        size_t k = n < 5552 ? n : 5552;   /* largest run that cannot overflow */
        n -= k;
        while (k--) { a += *p++; b += a; }
        a %= 65521u;
        b %= 65521u;
    }
    return (b << 16) | a;
}

static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    uint32_t table[256];
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
    uint32_t crc = 0xFFFFFFFFu;
    while (n--) crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* Write length, type and CRC around n payload bytes already at p + 8. */
static size_t finish_chunk(uint8_t *p, const char *type, size_t n)
{
    put_be32(p, (uint32_t)n);
    memcpy(p + 4, type, 4);
    put_be32(p + 8 + n, crc32_of(p + 4, n + 4));
    return n + 12;
}

/* zlib stream for src.  A symbol never costs more than 9 bits per input byte,
 * so dst needs n + n/8 + 16 bytes. */
static size_t zlib_compress(uint8_t *dst, const uint8_t *src, size_t n,
                            int32_t *head, int32_t *prev)
{
    BitWriter bw;
    memset(&bw, 0, sizeof bw);
    bw.p = dst;
    bw.p[bw.n++] = 0x78;    /* deflate, 32 KiB window */
    bw.p[bw.n++] = 0x01;
    put_bits(&bw, 1, 1);    /* final block */
    put_bits(&bw, 1, 2);    /* fixed Huffman */
    for (unsigned i = 0; i < HASH_SIZE; i++) head[i] = -1;

    size_t pos = 0;
    while (pos < n) {
        size_t best = 0, best_dist = 0;
        size_t limit = n - pos < MAX_MATCH ? n - pos : MAX_MATCH;
        if (limit >= MIN_MATCH) {
            int32_t cand = head[hash3(src + pos)];
            for (int c = 0; c < MAX_CHAIN && cand >= 0; c++) {
                size_t dist = pos - (size_t)cand;
                if (dist > WINDOW_SIZE) break;
                size_t len = 0;
                while (len < limit && src[(size_t)cand + len] == src[pos + len])
                    len++;
                if (len > best) {
                    best = len;
                    best_dist = dist;
                    if (len == limit) break;
                }
                int32_t older = prev[(size_t)cand & (WINDOW_SIZE - 1)];
                if (older >= cand) break;   /* slot reused by a newer position */
                cand = older;
            }
        }
        size_t step = 1;
        if (best >= MIN_MATCH) {
            put_match(&bw, (unsigned)best, (unsigned)best_dist);
            step = best;
        } else {
            put_symbol(&bw, src[pos]);
        }
        for (; step; step--, pos++) {
            if (n - pos < MIN_MATCH) continue;
            unsigned h = hash3(src + pos);
            prev[pos & (WINDOW_SIZE - 1)] = head[h];
            head[h] = (int32_t)pos;
        }
    }
    put_symbol(&bw, 256);
    if (bw.bits) put_bits(&bw, 0, 8 - bw.bits);
    put_be32(bw.p + bw.n, adler32_of(src, n));
    return bw.n + 4;
}

int png_encode_rgb(const uint8_t *rgb, int w, int h,
                   uint8_t **out, size_t *out_len)
{
    static const uint8_t signature[8] = {
        0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'
    };
    if (!rgb || !out || !out_len || w <= 0 || h <= 0 ||
        w > PNG_WRITE_MAX_DIM || h > PNG_WRITE_MAX_DIM)
        return -1;
    *out = NULL;
    *out_len = 0;

    size_t stride = (size_t)w * 3;
    size_t raw_len = (stride + 1) * (size_t)h;
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    int32_t *head = (int32_t *)malloc(HASH_SIZE * sizeof *head);
    int32_t *prev = (int32_t *)malloc(WINDOW_SIZE * sizeof *prev);
    /* signature + IHDR (25) + IDAT framing (12) + IEND (12) + zlib bound */
    uint8_t *png = (uint8_t *)malloc(raw_len + raw_len / 8 + 16 + 64);
    if (!raw || !head || !prev || !png) {
        free(raw); free(head); free(prev); free(png);
        return -1;
    }
    for (int y = 0; y < h; y++) {
        uint8_t *row = raw + (size_t)y * (stride + 1);
        row[0] = 0;     /* filter: none */
        memcpy(row + 1, rgb + (size_t)y * stride, stride);
    }

    size_t n = sizeof signature;
    memcpy(png, signature, sizeof signature);
    uint8_t *ihdr = png + n + 8;
    put_be32(ihdr, (uint32_t)w);
    put_be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8;        /* bits per channel */
    ihdr[9] = 2;        /* truecolour */
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    n += finish_chunk(png + n, "IHDR", 13);
    size_t z = zlib_compress(png + n + 8, raw, raw_len, head, prev);
    n += finish_chunk(png + n, "IDAT", z);
    n += finish_chunk(png + n, "IEND", 0);

    free(raw);
    free(head);
    free(prev);
    *out = png;
    *out_len = n;
    return 0;
}
