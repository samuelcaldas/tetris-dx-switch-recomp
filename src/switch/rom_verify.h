/**
 * @file rom_verify.h
 * @brief Pure, host-testable ROM identity verification for Tetris DX (SPEC-001).
 *
 * No dependency on libnx, SDL, or the GB Recompiled runtime: this header is
 * self-contained C99 so the host test suite can include it directly.
 *
 * The Switch layer uses this in switch_fill_rom() to verify the player's ROM
 * before it is handed to gb_context_load_rom(). The ROM is never embedded in
 * the NRO: it is read from the SD card at startup and checked here.
 *
 * Pinned identity (SPEC-001, tools/check_rom.py):
 *   file   "Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc"
 *   size   524288 bytes (512 KiB, 32 banks of 16 KiB)
 *   sha256 d349dc93423c6abcd775d3b6a8797df715a44a42ec837afb21bf17ae43b40a9e
 *   crc32  0x69989152 (1771606354 decimal; project notes write "69989152"
 *          which are the hex digits — see TETRISDX_ROM_CRC32)
 *   cart   0x03 MBC1+RAM+BATTERY, RAM size code 0x02 (8 KiB SRAM)
 */

#ifndef TETRISDX_ROM_VERIFY_H
#define TETRISDX_ROM_VERIFY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TETRISDX_ROM_SIZE 524288u
#define TETRISDX_ROM_SHA256_HEX \
    "d349dc93423c6abcd775d3b6a8797df715a44a42ec837afb21bf17ae43b40a9e"
#define TETRISDX_ROM_CRC32 0x69989152u /* 1771606354 decimal.
 * NOTE: project notes write this as "CRC32 69989152" — those are the HEX
 * digits (0x69989152), not the decimal value. IEEE CRC32 of the ROM file
 * is 0x69989152 = 1771606354; verified against Python binascii.crc32. */
#define TETRISDX_ROM_TITLE "TETRIS DX"

typedef enum TetrisdxRomVerifyResult {
    TETRISDX_ROM_OK = 0,
    TETRISDX_ROM_NULL_DATA,
    TETRISDX_ROM_BAD_SIZE,
    TETRISDX_ROM_BAD_HEADER,   /* title / cart type / size codes / entry point */
    TETRISDX_ROM_BAD_CHECKSUM, /* header checksum byte 0x14D */
    TETRISDX_ROM_BAD_SHA256,
    TETRISDX_ROM_BAD_CRC32,
} TetrisdxRomVerifyResult;

static inline const char* tetrisdx_rom_verify_reason_string(
    TetrisdxRomVerifyResult result) {
    switch (result) {
        case TETRISDX_ROM_OK: return "ok";
        case TETRISDX_ROM_NULL_DATA: return "null data";
        case TETRISDX_ROM_BAD_SIZE: return "wrong size (expected 524288 bytes)";
        case TETRISDX_ROM_BAD_HEADER: return "header mismatch (title/cart/size/entry)";
        case TETRISDX_ROM_BAD_CHECKSUM: return "header checksum mismatch";
        case TETRISDX_ROM_BAD_SHA256: return "SHA-256 mismatch";
        case TETRISDX_ROM_BAD_CRC32: return "CRC32 mismatch";
        default: return "unknown";
    }
}

/* ------------------------------------------------------------------ */
/* SHA-256 (FIPS 180-4). Small self-contained implementation so this    */
/* header does not depend on gbrt_hash.c. Verified against the known    */
/* vectors in the host smoke test (see src/switch/README.md).           */
/* ------------------------------------------------------------------ */

typedef struct TetrisdxSha256 {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t data[64];
    uint32_t datalen;
} TetrisdxSha256;

static inline uint32_t tetrisdx_sha256_rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32 - n));
}

static const uint32_t tetrisdx_sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
    0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
    0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
    0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
    0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
    0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
    0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
    0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static inline void tetrisdx_sha256_transform(TetrisdxSha256* ctx,
                                             const uint8_t data[64]) {
    uint32_t m[64];
    for (int i = 0; i < 16; ++i) {
        m[i] = ((uint32_t)data[i * 4] << 24) | ((uint32_t)data[i * 4 + 1] << 16) |
               ((uint32_t)data[i * 4 + 2] << 8) | ((uint32_t)data[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = tetrisdx_sha256_rotr(m[i - 15], 7) ^
                      tetrisdx_sha256_rotr(m[i - 15], 18) ^ (m[i - 15] >> 3);
        uint32_t s1 = tetrisdx_sha256_rotr(m[i - 2], 17) ^
                      tetrisdx_sha256_rotr(m[i - 2], 19) ^ (m[i - 2] >> 10);
        m[i] = m[i - 16] + s0 + m[i - 7] + s1;
    }
    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2];
    uint32_t d = ctx->state[3], e = ctx->state[4], f = ctx->state[5];
    uint32_t g = ctx->state[6], h = ctx->state[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t s1 = tetrisdx_sha256_rotr(e, 6) ^ tetrisdx_sha256_rotr(e, 11) ^
                      tetrisdx_sha256_rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t temp1 = h + s1 + ch + tetrisdx_sha256_k[i] + m[i];
        uint32_t s0 = tetrisdx_sha256_rotr(a, 2) ^ tetrisdx_sha256_rotr(a, 13) ^
                      tetrisdx_sha256_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }
    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

static inline void tetrisdx_sha256_init(TetrisdxSha256* ctx) {
    ctx->datalen = 0;
    ctx->bitlen = 0;
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
}

static inline void tetrisdx_sha256_update(TetrisdxSha256* ctx,
                                          const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        ctx->data[ctx->datalen] = data[i];
        ctx->datalen++;
        if (ctx->datalen == 64) {
            tetrisdx_sha256_transform(ctx, ctx->data);
            ctx->bitlen += 512;
            ctx->datalen = 0;
        }
    }
}

static inline void tetrisdx_sha256_final(TetrisdxSha256* ctx,
                                         uint8_t digest[32]) {
    uint32_t i = ctx->datalen;
    if (ctx->datalen < 56) {
        ctx->data[i++] = 0x80;
        while (i < 56) ctx->data[i++] = 0x00;
    } else {
        ctx->data[i++] = 0x80;
        while (i < 64) ctx->data[i++] = 0x00;
        tetrisdx_sha256_transform(ctx, ctx->data);
        memset(ctx->data, 0, 56);
    }
    ctx->bitlen += ctx->datalen * 8;
    ctx->data[63] = (uint8_t)(ctx->bitlen);
    ctx->data[62] = (uint8_t)(ctx->bitlen >> 8);
    ctx->data[61] = (uint8_t)(ctx->bitlen >> 16);
    ctx->data[60] = (uint8_t)(ctx->bitlen >> 24);
    ctx->data[59] = (uint8_t)(ctx->bitlen >> 32);
    ctx->data[58] = (uint8_t)(ctx->bitlen >> 40);
    ctx->data[57] = (uint8_t)(ctx->bitlen >> 48);
    ctx->data[56] = (uint8_t)(ctx->bitlen >> 56);
    tetrisdx_sha256_transform(ctx, ctx->data);
    for (i = 0; i < 4; ++i) {
        for (uint32_t j = 0; j < 8; ++j) {
            digest[i + (j * 4)] = (uint8_t)((ctx->state[j] >> (24 - i * 8)) & 0xFFu);
        }
    }
}

/** Compute the SHA-256 digest of a buffer. */
static inline void tetrisdx_sha256(const uint8_t* data, size_t size,
                                   uint8_t digest[32]) {
    TetrisdxSha256 ctx;
    tetrisdx_sha256_init(&ctx);
    tetrisdx_sha256_update(&ctx, data, size);
    tetrisdx_sha256_final(&ctx, digest);
}

/** Compare a digest against a lowercase hex string. Returns true on match. */
static inline bool tetrisdx_sha256_matches_hex(const uint8_t digest[32],
                                               const char* expected_hex) {
    static const char hex[] = "0123456789abcdef";
    if (!expected_hex) return false;
    for (int i = 0; i < 32; ++i) {
        if (expected_hex[i * 2] != hex[(digest[i] >> 4) & 0xF] ||
            expected_hex[i * 2 + 1] != hex[digest[i] & 0xF]) {
            return false;
        }
    }
    return expected_hex[64] == '\0';
}

/* ------------------------------------------------------------------ */
/* CRC32 (IEEE 802.3, poly 0xEDB88320, reflected). Bitwise version:     */
/* no table, no hidden state, fast enough for a one-shot 512 KiB check. */
/* ------------------------------------------------------------------ */

static inline uint32_t tetrisdx_crc32(const uint8_t* data, size_t size) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

/* ------------------------------------------------------------------ */
/* Header checks (SPEC-001).                                           */
/* ------------------------------------------------------------------ */

/** Header checksum: calc over 0x134..0x14C, stored at 0x14D. */
static inline bool tetrisdx_rom_header_checksum_ok(const uint8_t* data) {
    uint8_t chk = 0;
    for (uint16_t i = 0x134; i <= 0x14C; ++i) {
        chk = (uint8_t)(chk - data[i] - 1);
    }
    return chk == data[0x14D];
}

/** Structural header checks, without any hash. */
static inline bool tetrisdx_rom_header_ok(const uint8_t* data, size_t size) {
    if (!data || size < 0x150) return false;
    if (memcmp(data + 0x134, TETRISDX_ROM_TITLE, 9) != 0) return false;
    if (data[0x100] != 0x00 || data[0x101] != 0xC3 || data[0x102] != 0x50 ||
        data[0x103] != 0x01) {
        return false; /* entry: NOP; JP $0150 */
    }
    if (data[0x143] != 0x80) return false; /* CGB enhanced */
    if (data[0x146] != 0x03) return false; /* SGB enhanced */
    if (data[0x147] != 0x03) return false; /* MBC1+RAM+BATTERY */
    if (data[0x148] != 0x04) return false; /* 512 KiB ROM */
    if (data[0x149] != 0x02) return false; /* 8 KiB SRAM */
    return true;
}

/**
 * Full verification: size, header, header checksum, SHA-256, CRC32.
 * Fails closed: any mismatch returns false with a specific reason.
 * On success *reason_out (if given) is TETRISDX_ROM_OK.
 */
static inline bool tetrisdx_rom_verify(const uint8_t* data, size_t size,
                                       TetrisdxRomVerifyResult* reason_out) {
    TetrisdxRomVerifyResult reason = TETRISDX_ROM_OK;
    bool ok = false;
    if (!data) {
        reason = TETRISDX_ROM_NULL_DATA;
    } else if (size != TETRISDX_ROM_SIZE) {
        reason = TETRISDX_ROM_BAD_SIZE;
    } else if (!tetrisdx_rom_header_ok(data, size)) {
        reason = TETRISDX_ROM_BAD_HEADER;
    } else if (!tetrisdx_rom_header_checksum_ok(data)) {
        reason = TETRISDX_ROM_BAD_CHECKSUM;
    } else {
        uint8_t digest[32];
        tetrisdx_sha256(data, size, digest);
        if (!tetrisdx_sha256_matches_hex(digest, TETRISDX_ROM_SHA256_HEX)) {
            reason = TETRISDX_ROM_BAD_SHA256;
        } else if (tetrisdx_crc32(data, size) != TETRISDX_ROM_CRC32) {
            reason = TETRISDX_ROM_BAD_CRC32;
        } else {
            ok = true;
        }
    }
    if (reason_out) *reason_out = reason;
    return ok;
}

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_ROM_VERIFY_H */
