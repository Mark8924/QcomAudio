/*
 * qcom_battmgr_mipps.c - Mainline Linux XIAOMI_BATTMGR_SM8550 (qcom_battmgr.c +
 * 0011-xiaomi-battmgr.patch) + Xiaomi MiPPS 120W & Dual Fuel Gauge HMAC-SHA256
 * Authentication Engine for Xiaomi Pad 6S Pro (sheng, SM8550).
 */
#include "qcom_battmgr_mipps.h"
#include <stdio.h>
#include <string.h>

#if defined(_MSC_VER) || defined(_WIN32)
#define bm_snprintf _snprintf
#else
#define bm_snprintf snprintf
#endif

/* ============================================================================
 * Little-Endian / Big-Endian Wire Helpers
 * ========================================================================== */
static uint32_t bm_rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void bm_wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void bm_wr_le64(uint8_t *p, uint64_t v) {
    bm_wr_le32(p + 0, (uint32_t)(v & 0xFFFFFFFFULL));
    bm_wr_le32(p + 4, (uint32_t)((v >> 32) & 0xFFFFFFFFULL));
}

static uint16_t bm_rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t bm_rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static void bm_wr_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xFFU);
    p[1] = (uint8_t)((v >> 16) & 0xFFU);
    p[2] = (uint8_t)((v >> 8) & 0xFFU);
    p[3] = (uint8_t)(v & 0xFFU);
}

static void bm_log(BM_CLIENT *cli, const char *s) {
    if (cli && cli->ops.log_line) {
        cli->ops.log_line(cli->ops.ctx, s);
    }
}

/* ============================================================================
 * RFC 6234 SHA-256 & RFC 2104 HMAC-SHA256 (Zero External Dependencies)
 * ========================================================================== */
static const uint32_t kSha256K[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

static uint32_t sha_rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32U - n));
}

typedef struct _BM_SHA256_CTX {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buf[64];
    size_t   buflen;
} BM_SHA256_CTX;

static void sha256_transform(BM_SHA256_CTX *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (uint32_t i = 0; i < 16U; i++) {
        w[i] = bm_rd_be32(block + i * 4U);
    }
    for (uint32_t i = 16U; i < 64U; i++) {
        uint32_t s0 = sha_rotr(w[i - 15U], 7U) ^ sha_rotr(w[i - 15U], 18U) ^ (w[i - 15U] >> 3U);
        uint32_t s1 = sha_rotr(w[i - 2U], 17U) ^ sha_rotr(w[i - 2U], 19U) ^ (w[i - 2U] >> 10U);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];

    for (uint32_t i = 0; i < 64U; i++) {
        uint32_t S1 = sha_rotr(e, 6U) ^ sha_rotr(e, 11U) ^ sha_rotr(e, 25U);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + kSha256K[i] + w[i];
        uint32_t S0 = sha_rotr(a, 2U) ^ sha_rotr(a, 13U) ^ sha_rotr(a, 22U);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;

        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(BM_SHA256_CTX *ctx) {
    ctx->state[0] = 0x6a09e667U; ctx->state[1] = 0xbb67ae85U;
    ctx->state[2] = 0x3c6ef372U; ctx->state[3] = 0xa54ff53aU;
    ctx->state[4] = 0x510e527fU; ctx->state[5] = 0x9b05688cU;
    ctx->state[6] = 0x1f83d9abU; ctx->state[7] = 0x5be0cd19U;
    ctx->bitlen = 0ULL;
    ctx->buflen = 0U;
}

static void sha256_update(BM_SHA256_CTX *ctx, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        ctx->buf[ctx->buflen++] = data[i];
        if (ctx->buflen == 64U) {
            sha256_transform(ctx, ctx->buf);
            ctx->bitlen += 512ULL;
            ctx->buflen = 0U;
        }
    }
}

static void sha256_final(BM_SHA256_CTX *ctx, uint8_t out[32]) {
    uint64_t total_bits = ctx->bitlen + (uint64_t)ctx->buflen * 8ULL;
    ctx->buf[ctx->buflen++] = 0x80U;
    if (ctx->buflen > 56U) {
        while (ctx->buflen < 64U) ctx->buf[ctx->buflen++] = 0U;
        sha256_transform(ctx, ctx->buf);
        ctx->buflen = 0U;
    }
    while (ctx->buflen < 56U) ctx->buf[ctx->buflen++] = 0U;
    for (int i = 7; i >= 0; i--) {
        ctx->buf[56U + (size_t)(7 - i)] = (uint8_t)((total_bits >> (i * 8)) & 0xFFULL);
    }
    sha256_transform(ctx, ctx->buf);
    for (uint32_t i = 0; i < 8U; i++) {
        bm_wr_be32(out + i * 4U, ctx->state[i]);
    }
}

void bm_sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    BM_SHA256_CTX ctx;
    sha256_init(&ctx);
    if (data && len > 0U) sha256_update(&ctx, data, len);
    sha256_final(&ctx, out);
}

void bm_hmac_sha256(const uint8_t *key, size_t key_len,
                    const uint8_t *msg, size_t msg_len,
                    uint8_t out[32]) {
    uint8_t kblock[64];
    uint8_t ipad[64], opad[64], inner[32];
    memset(kblock, 0, sizeof(kblock));
    if (key_len > 64U) {
        bm_sha256(key, key_len, kblock);
    } else if (key && key_len > 0U) {
        memcpy(kblock, key, key_len);
    }
    for (size_t i = 0; i < 64U; i++) {
        ipad[i] = (uint8_t)(kblock[i] ^ 0x36U);
        opad[i] = (uint8_t)(kblock[i] ^ 0x5CU);
    }

    BM_SHA256_CTX ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, ipad, 64U);
    if (msg && msg_len > 0U) sha256_update(&ctx, msg, msg_len);
    sha256_final(&ctx, inner);

    sha256_init(&ctx);
    sha256_update(&ctx, opad, 64U);
    sha256_update(&ctx, inner, 32U);
    sha256_final(&ctx, out);
}

/* ============================================================================
 * Mainline xiaomi-mipps-auth Constants (SEEDS[10], KEYS[10], FG_KEYS[2])
 * ========================================================================== */
static const uint8_t kMippsSeeds[10][16] = {
    { 0xd6,0xe9,0x77,0x05,0x06,0xc7,0xf5,0xf4,0xdf,0x7a,0x40,0x00,0x8c,0x74,0x67,0xb8 },
    { 0x09,0x60,0x4e,0xb9,0xad,0x37,0xe1,0x7b,0xd6,0xb2,0xa4,0xf2,0xa3,0x51,0x59,0x84 },
    { 0xf6,0x29,0x5c,0xe3,0xbd,0xe8,0x67,0x8c,0x9f,0xfe,0xab,0x61,0x60,0x98,0xab,0xa0 },
    { 0xae,0x0c,0x8e,0xe9,0xb0,0x5b,0xa2,0x33,0x79,0x9b,0xad,0xcb,0x9f,0xa2,0x2b,0x41 },
    { 0x56,0xb7,0x47,0x0c,0x9d,0x6f,0x22,0xca,0x00,0x3e,0x40,0x32,0x6f,0xa7,0x7e,0xb5 },
    { 0x60,0x19,0xb4,0x57,0xcd,0x77,0xfd,0x5f,0xed,0xff,0xdc,0x3d,0x0e,0xd0,0x61,0x06 },
    { 0x09,0xe4,0x7c,0x32,0x76,0x0f,0xb2,0xfa,0xcf,0xc5,0x84,0x3d,0xf0,0x71,0x64,0x65 },
    { 0xa6,0x01,0x93,0x4c,0x14,0x03,0xbf,0xd9,0x55,0xeb,0xd7,0x7f,0x50,0x9b,0xa1,0x7f },
    { 0x3e,0x02,0xb4,0x4e,0x19,0xdc,0x24,0xf4,0x38,0xe6,0x2f,0x02,0x6a,0xde,0x4a,0xa7 },
    { 0x34,0x3d,0x6b,0x41,0xb9,0x00,0xbe,0xb4,0xc8,0xbf,0x0e,0x8f,0xa7,0xdf,0x8c,0x13 },
};

static const uint8_t kMippsKeys[10][32] = {
    { 0x5c,0x4d,0x41,0x79,0xda,0x15,0x01,0xed,0x11,0x74,0x74,0x92,0xe2,0x60,0x83,0xd9,
      0x6b,0x8f,0xbc,0x73,0xc8,0x2e,0x7b,0xdf,0x5d,0x32,0x55,0xc2,0xa0,0x36,0xa1,0xdc },
    { 0x45,0x54,0xea,0x90,0x7f,0xc3,0x25,0x0d,0x20,0x78,0xbd,0x62,0x77,0xd6,0xcf,0x0c,
      0xb8,0x23,0xe6,0x22,0x58,0xd0,0x87,0x37,0x8a,0xf2,0x9c,0x46,0x6b,0x10,0x10,0x26 },
    { 0x83,0xd3,0x06,0x25,0xcb,0x0f,0x7c,0xe6,0xd4,0x96,0x49,0xff,0x4c,0xfc,0xf9,0xce,
      0xbe,0x62,0x46,0x9b,0x57,0xe3,0x1b,0xa6,0x2d,0x01,0xde,0x28,0x10,0xff,0x62,0x1a },
    { 0xa1,0x44,0x73,0x05,0x16,0x6b,0x4a,0x78,0x6d,0xf5,0xdd,0xd7,0x07,0xa8,0x36,0x0a,
      0x73,0x28,0xce,0xd7,0x03,0x84,0x87,0x60,0x7f,0xa2,0x11,0x28,0xa1,0x5d,0x18,0x64 },
    { 0xe4,0xfb,0x00,0xaf,0xd1,0x51,0x86,0xaf,0x1a,0x44,0x50,0x20,0x05,0xd3,0xd1,0xb0,
      0xb1,0xe9,0xd1,0xa6,0x36,0xa5,0x1c,0x26,0x34,0x94,0x22,0xe7,0xdb,0xad,0xc2,0x73 },
    { 0x46,0xb8,0xca,0xe9,0xa4,0x6a,0x32,0x54,0xee,0x55,0x12,0x82,0xcf,0x07,0xb7,0xbb,
      0x6b,0x2e,0xf1,0x2b,0xf6,0x15,0x46,0x3c,0x23,0x9b,0xb6,0x3b,0x98,0x4e,0x42,0xa9 },
    { 0xea,0xf4,0x5b,0x6f,0xf3,0xcc,0xce,0x76,0x9e,0x82,0xbd,0x0b,0x00,0x7b,0x69,0xc4,
      0x06,0xa6,0x6b,0x98,0xf4,0x27,0xa2,0xbb,0xe4,0x55,0xd1,0xff,0xcb,0x1e,0xcd,0xcc },
    { 0xe7,0x87,0xdb,0x56,0x8b,0x7d,0x70,0x4d,0x29,0xcc,0x50,0xa2,0xbb,0x1e,0x97,0x1f,
      0x6f,0x1f,0xd7,0xfe,0x96,0x04,0xde,0xb4,0xd4,0xa1,0xa7,0xa7,0x2c,0x63,0xff,0x42 },
    { 0xb5,0xf7,0x04,0xa7,0x5d,0x0d,0xb5,0x4a,0x0b,0x5e,0x73,0x17,0x79,0x94,0x9b,0x32,
      0x11,0x05,0xad,0xc9,0xd5,0xc0,0x85,0x8c,0x50,0xef,0xc9,0xbf,0x92,0x89,0x2c,0xf4 },
    { 0xdf,0x47,0xcc,0x32,0x49,0x83,0x3b,0xde,0xfe,0xb4,0xa0,0x4a,0x25,0x74,0x89,0xfc,
      0x75,0x00,0xd8,0x27,0xb2,0xb6,0x6b,0x26,0x89,0xbd,0xed,0x7f,0xfe,0x49,0x46,0x5e },
};

static const uint8_t kFgKeys[2][32] = {
    { 0x45,0xf0,0xf5,0xa0,0x23,0xb0,0x9a,0x74,0x37,0xd9,0xb8,0x5a,0x6e,0xa2,0x03,0x35,
      0x39,0x32,0x1d,0x54,0x37,0xb9,0x54,0x3f,0x3f,0x22,0x92,0xe0,0xc9,0x66,0xd6,0x75 },
    { 0x02,0xb3,0xa8,0x5e,0xa4,0xc1,0xa6,0xdb,0x6f,0xbd,0x1f,0xd5,0x76,0x7c,0x1a,0x42,
      0x31,0x4f,0x37,0xba,0x7c,0x94,0x60,0xc9,0xed,0x79,0xa1,0x2b,0xb2,0xb5,0xd9,0x9c },
};

/* ============================================================================
 * Mainline Packing / Unpacking / Dual-FG Capacity Helpers
 * ========================================================================== */
void bm_vdm_pack_be16_to_wire(const uint8_t be16[16], uint8_t wire16[16]) {
    for (uint32_t i = 0; i < 4U; i++) {
        uint32_t w = bm_rd_be32(be16 + i * 4U);
        bm_wr_le32(wire16 + i * 4U, w);
    }
}

void bm_vdm_unpack_wire_to_be16(const uint8_t wire16[16], uint8_t be16[16]) {
    for (uint32_t i = 0; i < 4U; i++) {
        uint32_t w = bm_rd_le32(wire16 + i * 4U);
        bm_wr_be32(be16 + i * 4U, w);
    }
}

uint32_t bm_compute_dual_fg_percent(uint32_t fg1_rm, uint32_t fg1_fcc,
                                    uint32_t fg2_rm, uint32_t fg2_fcc,
                                    uint32_t fallback_cap_x100, int has_fg) {
    uint32_t pct = 0U;
    if (has_fg) {
        uint64_t rm  = (uint64_t)fg1_rm + (uint64_t)fg2_rm;
        uint64_t fcc = (uint64_t)fg1_fcc + (uint64_t)fg2_fcc;
        if (fcc > 0ULL) {
            uint64_t rounded = (rm * 100ULL + (fcc / 2ULL)) / fcc;
            return (rounded > 100ULL) ? 100U : (uint32_t)rounded;
        }
    }
    pct = (fallback_cap_x100 + 50U) / 100U;
    return (pct > 100U) ? 100U : pct;
}

/* ============================================================================
 * Client Init & Serialized Wire Request/Response Engine
 * ========================================================================== */
void bm_client_init(BM_CLIENT *cli, const BM_IO_OPS *ops) {
    memset(cli, 0, sizeof(*cli));
    if (ops) cli->ops = *ops;
}

static int bm_is_stopping(BM_CLIENT *cli) {
    return (cli->ops.is_stopping && cli->ops.is_stopping(cli->ops.ctx)) ? 1 : 0;
}

static void bm_write_hdr_ex(uint8_t out[12], uint32_t owner, uint32_t type, uint32_t opcode) {
    bm_wr_le32(out + 0, owner);
    bm_wr_le32(out + 4, type);
    bm_wr_le32(out + 8, opcode);
}

static void bm_write_hdr(uint8_t out[12], uint32_t opcode) {
    bm_write_hdr_ex(out, PMIC_GLINK_OWNER_BATTMGR, PMIC_GLINK_REQ_RESP, opcode);
}

void bm_handle_async_packet(BM_CLIENT *cli, const uint8_t *pkt, uint32_t len) {
    if (!cli || !pkt || len < 12U) return;
    uint32_t owner  = bm_rd_le32(pkt + 0);
    uint32_t opcode = bm_rd_le32(pkt + 8);

    if (owner == PMIC_GLINK_OWNER_BATTMGR) {
        if (opcode == BATTMGR_NOTIFICATION) {
            cli->notif_count++;
            cli->notif_pending = 1;
        }
        return;
    }

    if (owner == PMIC_GLINK_OWNER_USBC_PAN) {
        uint32_t op_low = opcode & 0xFFU;
        if (op_low == USBC_NOTIFY_IND || op_low == USBC_SC8180X_NOTIFY_IND) {
            uint32_t port = (len >= 13U) ? (uint32_t)pkt[12] : 0U;
            uint32_t ori  = (len >= 14U) ? (uint32_t)pkt[13] : 0U;
            uint32_t mux  = (len >= 15U) ? (uint32_t)pkt[14] : 0U;
            uint32_t svid = (opcode >> 16) & 0xFFFFU;
            if (op_low == USBC_SC8180X_NOTIFY_IND && len >= 16U) {
                uint32_t n = bm_rd_le32(pkt + 12);
                port = n & 0xFFU;
                ori  = (n >> 8) & 0xFFU;
                mux  = (n >> 16) & 0xFFU;
            }
            cli->pan_ack_port    = port;
            cli->pan_ack_pending = 1;
            char msg[128];
            bm_snprintf(msg, sizeof(msg) - 1U,
                        "[USBC-PAN] ind op=0x%02x port=%u ori=%u mux=%u svid=0x%04x len=%u\r\n",
                        (unsigned)op_low, (unsigned)port, (unsigned)ori, (unsigned)mux,
                        (unsigned)svid, (unsigned)len);
            msg[sizeof(msg) - 1U] = 0;
            bm_log(cli, msg);
        }
        return;
    }

    if (owner == PMIC_GLINK_OWNER_USBC) {
        if (opcode == UC_UCSI_USBC_NOTIFY_IND) {
            uint32_t notif = (len >= 16U) ? bm_rd_le32(pkt + 12) : 0U;
            uint32_t rcv   = (len >= 20U) ? bm_rd_le32(pkt + 16) : 0U;
            cli->ucsi_notify_pending = 1;
            char msg[112];
            bm_snprintf(msg, sizeof(msg) - 1U,
                        "[UCSI-IND] notif=0x%08x recv=%u len=%u\r\n",
                        (unsigned)notif, (unsigned)rcv, (unsigned)len);
            msg[sizeof(msg) - 1U] = 0;
            bm_log(cli, msg);
        }
        return;
    }
}

/* Send one PMIC_GLINK request and wait up to timeout_ms for its matching response.
 * Any asynchronous BATTMGR / USBC / UCSI indications arriving mid-flight are
 * dispatched to bm_handle_async_packet without breaking the in-flight request. */
static int bm_transact(BM_CLIENT *cli,
                       const uint8_t *req, uint32_t req_len,
                       uint32_t expect_opcode, int match_prop, uint32_t expect_prop,
                       uint32_t timeout_ms,
                       uint32_t *out_val,
                       uint8_t *out_data, uint32_t out_data_cap, uint32_t *out_data_len) {
    if (!cli || !cli->ops.send_pkt || !cli->ops.recv_pkt) return -1;
    if (bm_is_stopping(cli)) return -2;

    if (cli->ops.send_pkt(cli->ops.ctx, req, req_len) != 0) {
        return -3;
    }

    uint64_t start_ms = cli->ops.now_ms ? cli->ops.now_ms(cli->ops.ctx) : 0ULL;
    uint32_t elapsed = 0U;
    uint8_t  rx[640];

    while (elapsed < timeout_ms && !bm_is_stopping(cli)) {
        uint32_t rem = timeout_ms - elapsed;
        if (rem > 250U) rem = 250U;
        int n = cli->ops.recv_pkt(cli->ops.ctx, rx, sizeof(rx), rem);
        if (n < 0) return -4;
        if (n >= 12) {
            uint32_t owner  = bm_rd_le32(rx + 0);
            uint32_t type   = bm_rd_le32(rx + 4);
            uint32_t opcode = bm_rd_le32(rx + 8);
            int type_ok = (type == PMIC_GLINK_REQ_RESP) ||
                          (expect_opcode == BATTMGR_REQUEST_NOTIFICATION && type == PMIC_GLINK_NOTIFY);
            if (owner == PMIC_GLINK_OWNER_BATTMGR && opcode == expect_opcode && type_ok) {
                uint32_t plen = (uint32_t)n - 12U;
                if (!match_prop) {
                    if (out_val) *out_val = (plen >= 4U) ? bm_rd_le32(rx + 12) : 0U;
                    if (out_data_len) *out_data_len = 0U;
                    return 0;
                }
                if (plen >= 4U) {
                    uint32_t prop = bm_rd_le32(rx + 12);
                    if (prop == expect_prop) {
                        /* Match mainline 0011-xiaomi-battmgr.patch:840-863 exactly:
                         *   plen == 12 -> scalar intval {property, value, result}
                         *   plen > 4   -> variable-length Xiaomi data {property, data[]} */
                        if (plen == 12U) {
                            uint32_t val = bm_rd_le32(rx + 16);
                            uint32_t res = bm_rd_le32(rx + 20);
                            if (res != 0U) return -(int)res;
                            if (out_val) *out_val = val;
                            if (out_data_len) *out_data_len = 0U;
                            return 0;
                        }
                        if ((opcode == BATTMGR_XM_PROPERTY_GET || opcode == BATTMGR_XM_PROPERTY_SET) && plen > 4U) {
                            uint32_t dlen = plen - 4U;
                            if (dlen > 32U) dlen = 32U;
                            if (out_val && dlen >= 4U) *out_val = bm_rd_le32(rx + 16);
                            if (out_data && out_data_cap > 0U) {
                                uint32_t copy = (dlen < out_data_cap) ? dlen : out_data_cap;
                                memcpy(out_data, rx + 16, copy);
                            }
                            if (out_data_len) *out_data_len = dlen;
                            return 0;
                        }
                        return -5;
                    }
                }
            } else {
                bm_handle_async_packet(cli, rx, (uint32_t)n);
            }
        }
        if (cli->ops.now_ms) {
            uint64_t now = cli->ops.now_ms(cli->ops.ctx);
            elapsed = (now >= start_ms) ? (uint32_t)(now - start_ms) : timeout_ms;
        } else {
            elapsed += rem;
        }
    }
    return -60; /* timeout */
}

int bm_enable_notifications(BM_CLIENT *cli) {
    /* Exact mainline qcom_battmgr_enable_worker (qcom_battmgr.c:2295):
     *   hdr.type = PMIC_GLINK_NOTIFY (2), zeroed payload. */
    uint8_t req[28];
    memset(req, 0, sizeof(req));
    bm_write_hdr_ex(req, PMIC_GLINK_OWNER_BATTMGR, PMIC_GLINK_NOTIFY, BATTMGR_REQUEST_NOTIFICATION);
    return bm_transact(cli, req, sizeof(req), BATTMGR_REQUEST_NOTIFICATION, 0, 0U, 1000U, NULL, NULL, 0U, NULL);
}

/* ============================================================================
 * Mainline pmic_glink_altmode (OWNER 32780) + ucsi_glink (OWNER 32779)
 * Keeps ADSP charger_pd Type-C / PD / UCSI state machine alive & unblocked.
 * ========================================================================== */
static int bm_usbc_pan_write(BM_CLIENT *cli, uint32_t cmd, uint32_t arg) {
    if (!cli || !cli->ops.send_pkt || !cli->ops.recv_pkt) return -1;
    uint8_t req[24];
    memset(req, 0, sizeof(req));
    bm_write_hdr_ex(req, PMIC_GLINK_OWNER_USBC_PAN, PMIC_GLINK_REQ_RESP, USBC_CMD_WRITE_REQ);
    bm_wr_le32(req + 12, cmd);
    bm_wr_le32(req + 16, arg);
    bm_wr_le32(req + 20, 0U);
    if (cli->ops.send_pkt(cli->ops.ctx, req, sizeof(req)) != 0) return -3;

    uint64_t t0 = cli->ops.now_ms ? cli->ops.now_ms(cli->ops.ctx) : 0ULL;
    uint32_t el = 0U;
    uint8_t rx[640];
    while (el < 500U && !bm_is_stopping(cli)) {
        int n = cli->ops.recv_pkt(cli->ops.ctx, rx, sizeof(rx), 100U);
        if (n < 0) return -4;
        if (n >= 12) {
            uint32_t owner  = bm_rd_le32(rx + 0);
            uint32_t opcode = bm_rd_le32(rx + 8);
            if (owner == PMIC_GLINK_OWNER_USBC_PAN && (opcode & 0xFFU) == USBC_CMD_WRITE_REQ) {
                return 0;
            }
            bm_handle_async_packet(cli, rx, (uint32_t)n);
        }
        if (cli->ops.now_ms) {
            uint64_t now = cli->ops.now_ms(cli->ops.ctx);
            el = (now >= t0) ? (uint32_t)(now - t0) : 500U;
        } else {
            el += 100U;
        }
    }
    return -60;
}

static uint32_t bm_ucsi_effective_blen(const BM_CLIENT *cli) {
    if (!cli || cli->ucsi_buf_len < UCSI_BUF_V1_SIZE ||
        cli->ucsi_buf_len > (uint32_t)sizeof(cli->ucsi_buf)) {
        return UCSI_BUF_V1_SIZE;
    }
    return cli->ucsi_buf_len;
}

static int bm_ucsi_read_buf(BM_CLIENT *cli, uint8_t *out_buf, uint32_t *out_blen) {
    if (!cli || !cli->ops.send_pkt || !cli->ops.recv_pkt) return -1;
    uint8_t req[12];
    bm_write_hdr_ex(req, PMIC_GLINK_OWNER_USBC, PMIC_GLINK_REQ_RESP, UC_UCSI_READ_BUF_REQ);
    if (cli->ops.send_pkt(cli->ops.ctx, req, sizeof(req)) != 0) return -3;

    uint64_t t0 = cli->ops.now_ms ? cli->ops.now_ms(cli->ops.ctx) : 0ULL;
    uint32_t el = 0U;
    uint8_t rx[640];
    while (el < 600U && !bm_is_stopping(cli)) {
        int n = cli->ops.recv_pkt(cli->ops.ctx, rx, sizeof(rx), 100U);
        if (n < 0) return -4;
        if (n >= 12) {
            uint32_t owner  = bm_rd_le32(rx + 0);
            uint32_t opcode = bm_rd_le32(rx + 8);
            if (owner == PMIC_GLINK_OWNER_USBC && opcode == UC_UCSI_READ_BUF_REQ) {
                if ((uint32_t)n < 12U + UCSI_BUF_V1_SIZE + 4U) return -5;
                uint32_t raw_blen = (uint32_t)n - 16U;
                uint32_t ret_code = bm_rd_le32(rx + (uint32_t)n - 4U);
                if (ret_code != 0U) return -(int)ret_code;
                uint32_t clamped = raw_blen;
                if (clamped < UCSI_BUF_V1_SIZE) clamped = UCSI_BUF_V1_SIZE;
                if (clamped > (uint32_t)sizeof(cli->ucsi_buf)) {
                    clamped = (uint32_t)sizeof(cli->ucsi_buf);
                }
                if (cli->ucsi_buf_len == 0U) {
                    cli->ucsi_buf_len = clamped;
                }
                uint32_t blen = bm_ucsi_effective_blen(cli);
                if (blen > clamped) blen = clamped;
                memset(cli->ucsi_buf, 0, sizeof(cli->ucsi_buf));
                memcpy(cli->ucsi_buf, rx + 12U, blen);
                if (out_buf) {
                    memset(out_buf, 0, UCSI_BUF_V2_SIZE);
                    memcpy(out_buf, cli->ucsi_buf, blen);
                }
                if (out_blen) *out_blen = blen;
                return 0;
            }
            bm_handle_async_packet(cli, rx, (uint32_t)n);
        }
        if (cli->ops.now_ms) {
            uint64_t now = cli->ops.now_ms(cli->ops.ctx);
            el = (now >= t0) ? (uint32_t)(now - t0) : 600U;
        } else {
            el += 100U;
        }
    }
    return -60;
}

static int bm_ucsi_write_ctrl(BM_CLIENT *cli, uint64_t command) {
    if (!cli || !cli->ops.send_pkt || !cli->ops.recv_pkt || cli->ucsi_version == 0U) return -1;
    uint32_t blen = bm_ucsi_effective_blen(cli);
    uint32_t req_len = 12U + blen + 4U;
    uint8_t req[12U + UCSI_BUF_V2_SIZE + 4U];
    memset(req, 0, req_len);
    bm_write_hdr_ex(req, PMIC_GLINK_OWNER_USBC, PMIC_GLINK_REQ_RESP, UC_UCSI_WRITE_BUF_REQ);
    bm_wr_le64(req + 12U + UCSI_OFF_CONTROL, command);
    if (cli->ops.send_pkt(cli->ops.ctx, req, req_len) != 0) return -3;

    uint64_t t0 = cli->ops.now_ms ? cli->ops.now_ms(cli->ops.ctx) : 0ULL;
    uint32_t el = 0U;
    uint8_t rx[640];
    while (el < 600U && !bm_is_stopping(cli)) {
        int n = cli->ops.recv_pkt(cli->ops.ctx, rx, sizeof(rx), 100U);
        if (n < 0) return -4;
        if (n >= 12) {
            uint32_t owner  = bm_rd_le32(rx + 0);
            uint32_t opcode = bm_rd_le32(rx + 8);
            if (owner == PMIC_GLINK_OWNER_USBC && opcode == UC_UCSI_WRITE_BUF_REQ) {
                uint32_t rc = (n >= 16) ? bm_rd_le32(rx + 12) : 0U;
                return (rc == 0U) ? 0 : -(int)rc;
            }
            bm_handle_async_packet(cli, rx, (uint32_t)n);
        }
        if (cli->ops.now_ms) {
            uint64_t now = cli->ops.now_ms(cli->ops.ctx);
            el = (now >= t0) ? (uint32_t)(now - t0) : 600U;
        } else {
            el += 100U;
        }
    }
    return -60;
}

static int bm_ucsi_wait_cci(BM_CLIENT *cli, uint32_t mask, uint32_t timeout_ms,
                            uint32_t *out_cci) {
    uint64_t t0 = cli->ops.now_ms ? cli->ops.now_ms(cli->ops.ctx) : 0ULL;
    uint32_t el = 0U;
    uint32_t cci = 0U;
    while (el < timeout_ms && !bm_is_stopping(cli)) {
        uint32_t blen = 0U;
        if (bm_ucsi_read_buf(cli, NULL, &blen) == 0) {
            cci = bm_rd_le32(cli->ucsi_buf + UCSI_OFF_CCI);
            cli->ucsi_last_cci = cci;
            if (out_cci) *out_cci = cci;
            if ((cci & mask) != 0U) return 0;
        }
        if (cli->ucsi_notify_pending) {
            cli->ucsi_notify_pending = 0;
            continue;
        }
        if (cli->ops.sleep_ms) cli->ops.sleep_ms(cli->ops.ctx, 20U);
        if (cli->ops.now_ms) {
            uint64_t now = cli->ops.now_ms(cli->ops.ctx);
            el = (now >= t0) ? (uint32_t)(now - t0) : timeout_ms;
        } else {
            el += 20U;
        }
    }
    return -60;
}

uint64_t bm_ucsi_supported_ntfy(uint16_t version, uint16_t features) {
    uint64_t ntfy = UCSI_NTFY_ALL_BASE;
    if (!(features & UCSI_CAP_ALT_MODE_DETAILS)) {
        ntfy &= ~UCSI_NTFY_CAM_CHANGE;
    }
    if (!(features & UCSI_CAP_PDO_DETAILS)) {
        ntfy &= ~(UCSI_NTFY_PWR_LEVEL_CHANGE | UCSI_NTFY_CAP_CHANGE);
    }
    if (!(features & UCSI_CAP_EXT_SUPPLY_NTFY)) {
        ntfy &= ~UCSI_NTFY_EXT_PWR_SRC_CHANGE;
    }
    if (!(features & UCSI_CAP_PD_RESET)) {
        ntfy &= ~UCSI_NTFY_PD_RESET_COMPLETE;
    }
    if (version <= 0x0120U) {
        return ntfy;
    }
    ntfy |= UCSI_NTFY_SINK_PATH_STS_CHANGE;
    if (features & UCSI_CAP_GET_ATTENTION_VDO) {
        ntfy |= UCSI_NTFY_ATTENTION;
    }
    if (features & UCSI_CAP_FW_UPDATE_REQ) {
        ntfy |= UCSI_NTFY_LPM_FW_UPDATE_REQ;
    }
    if (features & UCSI_CAP_SECURITY_REQ) {
        ntfy |= UCSI_NTFY_SECURITY_REQ_PARTNER;
    }
    if (features & UCSI_CAP_SET_RETIMER_MODE) {
        ntfy |= UCSI_NTFY_SET_RETIMER_MODE;
    }
    return ntfy;
}

/* Mainline ucsi_acknowledge(): write UCSI_ACK_CC_CI with a single ACK bit
 * (either UCSI_ACK_COMMAND_COMPLETE or UCSI_ACK_CONNECTOR_CHANGE -- NEVER both
 * combined, and NEVER UCSI_ACK_CONNECTOR_CHANGE when CCI[7:1] == 0 per UCSI 6.5.4),
 * then wait for UCSI_CCI_ACK_COMPLETE (BIT(29)). */
static int bm_ucsi_ack_bits(BM_CLIENT *cli, uint64_t ack_bits) {
    uint64_t cmd = UCSI_CMD_ACK_CC_CI | ack_bits;
    int wrc = bm_ucsi_write_ctrl(cli, cmd);
    if (wrc != 0) return wrc;
    uint32_t cci = 0U;
    return bm_ucsi_wait_cci(cli, UCSI_CCI_ACK_COMPLETE, 1000U, &cci);
}

/* Mainline ucsi_reset_ppm(): clear any stale UCSI_CCI_RESET_COMPLETE via SET_NTFY_ENABLE(0)
 * first, then send PPM_RESET and retry if CCI shows any other active status bit. */
static int bm_ucsi_reset_ppm(BM_CLIENT *cli, uint32_t *out_cci) {
    uint32_t blen = 0U, cci = 0U;
    int rc = bm_ucsi_read_buf(cli, NULL, &blen);
    if (rc != 0) return rc;
    cci = bm_rd_le32(cli->ucsi_buf + UCSI_OFF_CCI);
    cli->ucsi_last_cci = cci;

    if ((cci & UCSI_CCI_RESET_COMPLETE) != 0U) {
        rc = bm_ucsi_write_ctrl(cli, UCSI_CMD_SET_NTFY_ENABLE);
        if (rc != 0) return rc;
        (void)bm_ucsi_wait_cci(cli, UCSI_CCI_COMMAND_COMPLETE, 1000U, &cci);
    }

    rc = bm_ucsi_write_ctrl(cli, UCSI_CMD_PPM_RESET);
    if (rc != 0) return rc;

    uint64_t t0 = cli->ops.now_ms ? cli->ops.now_ms(cli->ops.ctx) : 0ULL;
    uint32_t el = 0U;
    while (el < 2000U && !bm_is_stopping(cli)) {
        if (cli->ops.sleep_ms) cli->ops.sleep_ms(cli->ops.ctx, 20U);
        rc = bm_ucsi_read_buf(cli, NULL, &blen);
        if (rc != 0) return rc;
        cci = bm_rd_le32(cli->ucsi_buf + UCSI_OFF_CCI);
        cli->ucsi_last_cci = cci;
        if ((cci & UCSI_CCI_RESET_COMPLETE) != 0U) {
            if (out_cci) *out_cci = cci;
            return 0;
        }
        if ((cci & ~UCSI_CCI_RESET_COMPLETE) != 0U) {
            rc = bm_ucsi_write_ctrl(cli, UCSI_CMD_PPM_RESET);
            if (rc != 0) return rc;
        }
        if (cli->ops.now_ms) {
            uint64_t now = cli->ops.now_ms(cli->ops.ctx);
            el = (now >= t0) ? (uint32_t)(now - t0) : 2000U;
        } else {
            el += 20U;
        }
    }
    if (out_cci) *out_cci = cci;
    return -60;
}

/* Mainline ucsi_run_command(): send command, wait COMMAND_COMPLETE (handling BUSY->CANCEL),
 * copy MESSAGE_IN before ACKing COMMAND_COMPLETE only (bit 17), then wait for ACK_COMPLETE. */
static int bm_ucsi_run_cmd(BM_CLIENT *cli, uint64_t command,
                           uint8_t *out_msg_in, uint32_t msg_in_cap, uint32_t *out_cci) {
    uint32_t cci = 0U;
    int rc = bm_ucsi_write_ctrl(cli, command);
    if (rc != 0) return rc;

    rc = bm_ucsi_wait_cci(cli, UCSI_CCI_COMMAND_COMPLETE | UCSI_CCI_BUSY, 1500U, &cci);
    if (out_cci) *out_cci = cci;

    if ((cci & UCSI_CCI_BUSY) != 0U) {
        if (bm_ucsi_write_ctrl(cli, UCSI_CMD_CANCEL) == 0) {
            uint32_t c2 = 0U;
            (void)bm_ucsi_wait_cci(cli, UCSI_CCI_CANCEL_COMPLETE | UCSI_CCI_COMMAND_COMPLETE, 1000U, &c2);
            (void)bm_ucsi_ack_bits(cli, UCSI_ACK_COMMAND_COMPLETE);
        }
        return -16; /* EBUSY */
    }
    if (rc != 0) return rc;
    if ((cci & UCSI_CCI_COMMAND_COMPLETE) == 0U) return -5;

    int err = 0;
    if ((cci & UCSI_CCI_NOT_SUPPORTED) != 0U) {
        err = -95; /* EOPNOTSUPP */
    } else if ((cci & UCSI_CCI_ERROR) != 0U) {
        err = -5;  /* EIO */
    } else if (out_msg_in && msg_in_cap > 0U) {
        uint32_t avail = bm_ucsi_effective_blen(cli) - UCSI_OFF_MESSAGE_IN;
        uint32_t copy = (msg_in_cap < avail) ? msg_in_cap : avail;
        memcpy(out_msg_in, cli->ucsi_buf + UCSI_OFF_MESSAGE_IN, copy);
    }

    int ack_rc = bm_ucsi_ack_bits(cli, UCSI_ACK_COMMAND_COMPLETE);
    if (ack_rc != 0) return ack_rc;
    return err;
}

/* Mainline ucsi_handle_connector_change() / UCSI 6.5.4:
 *   1. Run GET_CONNECTOR_STATUS(port) and ACK COMMAND_COMPLETE (bit 17 only).
 *   2. Send a SEPARATE ACK_CC_CI with CONNECTOR_CHANGE (bit 16 only, NOT bit 17)
 *      and wait for UCSI_CCI_ACK_COMPLETE. */
static int bm_ucsi_handle_conn_change(BM_CLIENT *cli, uint32_t port,
                                      uint8_t *out_cstat, uint32_t cstat_cap, uint32_t *out_cci) {
    int rc = bm_ucsi_run_cmd(cli, UCSI_CMD_GET_CONNECTOR_STATUS | ((uint64_t)port << 16),
                             out_cstat, cstat_cap, out_cci);
    if (rc == 0 || rc == -5 || rc == -95) {
        int ci_rc = bm_ucsi_ack_bits(cli, UCSI_ACK_CONNECTOR_CHANGE);
        if (rc == 0 && ci_rc != 0) return ci_rc;
    }
    return rc;
}

int bm_usbc_init(BM_CLIENT *cli) {
    if (!cli) return -1;
    int pan_rc = bm_usbc_pan_write(cli, ALTMODE_PAN_EN, 0U);

    uint32_t blen = 0U;
    int rd_rc = bm_ucsi_read_buf(cli, NULL, &blen);
    int rst_rc = -1, ntfy1_rc = -1, cap_rc = -1, ntfy2_rc = -1;
    uint32_t cci = 0U, conn1 = 0U, ccap1 = 0U;

    if (rd_rc == 0) {
        cli->ucsi_version = bm_rd_le16(cli->ucsi_buf + UCSI_OFF_VERSION);
        cci = bm_rd_le32(cli->ucsi_buf + UCSI_OFF_CCI);
        cli->ucsi_last_cci = cci;
    }

    if (cli->ucsi_version != 0U) {
        /* Exact mainline ucsi_init() sequence (drivers/usb/typec/ucsi/ucsi.c:2088-2156):
         *   1. ucsi_reset_ppm()
         *   2. SET_NOTIFICATION_ENABLE(CMD_COMPLETE | ERROR) + ACK_CC
         *   3. GET_CAPABILITY -> num_connectors & features + ACK_CC
         *   4. GET_CONNECTOR_CAPABILITY + GET_CONNECTOR_STATUS for each connector (ACK_CC only, NO ACK_CI)
         *   5. SET_NOTIFICATION_ENABLE(supported_ntfy) + ACK_CC
         *   6. Drain any pending connector change in final CCI (GET_CONNECTOR_STATUS + ACK_CC, then separate ACK_CI) */
        rst_rc = bm_ucsi_reset_ppm(cli, &cci);
        if (rst_rc == 0) {
            ntfy1_rc = bm_ucsi_run_cmd(cli,
                UCSI_CMD_SET_NTFY_ENABLE | UCSI_NTFY_CMD_COMPLETE | UCSI_NTFY_ERROR,
                NULL, 0U, &cci);
        }
        if (ntfy1_rc == 0) {
            uint8_t cap[16];
            memset(cap, 0, sizeof(cap));
            cap_rc = bm_ucsi_run_cmd(cli, UCSI_CMD_GET_CAPABILITY, cap, sizeof(cap), &cci);
            if (cap_rc == 0) {
                uint8_t ncon = cap[4] & 0x7FU;
                uint16_t feat = bm_rd_le16(cap + 5);
                if (ncon == 0U) ncon = 1U;
                if (ncon > 3U) ncon = 3U;
                cli->ucsi_num_connectors = ncon;
                cli->ucsi_features       = feat;

                for (uint8_t c = 1U; c <= ncon; c++) {
                    uint8_t ccap_raw[4];
                    uint8_t cstat_raw[16];
                    memset(ccap_raw, 0, sizeof(ccap_raw));
                    memset(cstat_raw, 0, sizeof(cstat_raw));
                    if (bm_ucsi_run_cmd(cli, UCSI_CMD_GET_CONNECTOR_CAP | ((uint64_t)c << 16),
                                        ccap_raw, sizeof(ccap_raw), &cci) == 0 && c == 1U) {
                        ccap1 = bm_rd_le32(ccap_raw);
                        cli->ucsi_last_conn_cap = ccap1;
                    }
                    if (bm_ucsi_run_cmd(cli, UCSI_CMD_GET_CONNECTOR_STATUS | ((uint64_t)c << 16),
                                        cstat_raw, sizeof(cstat_raw), &cci) == 0 && c == 1U) {
                        conn1 = bm_rd_le32(cstat_raw);
                        cli->ucsi_last_conn_stat = conn1;
                    }
                }

                uint64_t ntfy = bm_ucsi_supported_ntfy(cli->ucsi_version, cli->ucsi_features);
                cli->ucsi_ntfy_mask = ntfy;
                ntfy2_rc = bm_ucsi_run_cmd(cli, UCSI_CMD_SET_NTFY_ENABLE | ntfy, NULL, 0U, &cci);
                if (ntfy2_rc == 0) {
                    cli->ucsi_ready = 1;
                    if (bm_ucsi_read_buf(cli, NULL, &blen) == 0) {
                        cci = bm_rd_le32(cli->ucsi_buf + UCSI_OFF_CCI);
                        cli->ucsi_last_cci = cci;
                        if ((cci & UCSI_CCI_BUSY) == 0U) {
                            uint32_t pcon = UCSI_CCI_CONNECTOR(cci);
                            if (pcon >= 1U && pcon <= ncon) {
                                uint8_t cstat_raw[16];
                                memset(cstat_raw, 0, sizeof(cstat_raw));
                                if (bm_ucsi_handle_conn_change(cli, pcon, cstat_raw, sizeof(cstat_raw), &cci) == 0 &&
                                    pcon == 1U) {
                                    conn1 = bm_rd_le32(cstat_raw);
                                    cli->ucsi_last_conn_stat = conn1;
                                }
                            }
                        }
                    }
                }
            }
        }
        /* Clear any command-completion async notifications generated during init */
        cli->ucsi_notify_pending = 0;
    }

    {
        char msg[224];
        bm_snprintf(msg, sizeof(msg) - 1U,
                    "[USBC] init pan_en=%d ucsi_rd=%d ver=0x%04x blen=%u rst=%d n1=%d cap=%d ncon=%u feat=0x%04x n2=%d ntfy=0x%llx cci=0x%08x ccap1=0x%08x conn1=0x%08x\r\n",
                    pan_rc, rd_rc, (unsigned)cli->ucsi_version, (unsigned)bm_ucsi_effective_blen(cli),
                    rst_rc, ntfy1_rc, cap_rc, (unsigned)cli->ucsi_num_connectors,
                    (unsigned)cli->ucsi_features, ntfy2_rc,
                    (unsigned long long)cli->ucsi_ntfy_mask,
                    (unsigned)cci, (unsigned)ccap1, (unsigned)conn1);
        msg[sizeof(msg) - 1U] = 0;
        bm_log(cli, msg);
    }
    return (pan_rc == 0 || cli->ucsi_ready) ? 0 : -1;
}

void bm_service_usbc_pending(BM_CLIENT *cli) {
    if (!cli) return;

    if (cli->pan_ack_pending) {
        uint32_t port = cli->pan_ack_port;
        cli->pan_ack_pending = 0;
        int rc = bm_usbc_pan_write(cli, ALTMODE_PAN_ACK, port);
        char msg[96];
        bm_snprintf(msg, sizeof(msg) - 1U, "[USBC-PAN] sent PAN_ACK port=%u rc=%d\r\n", (unsigned)port, rc);
        msg[sizeof(msg) - 1U] = 0;
        bm_log(cli, msg);
    }

    if (cli->ucsi_notify_pending && cli->ucsi_version != 0U) {
        cli->ucsi_notify_pending = 0;
        uint32_t blen = 0U;
        if (bm_ucsi_read_buf(cli, NULL, &blen) == 0) {
            uint32_t cci = bm_rd_le32(cli->ucsi_buf + UCSI_OFF_CCI);
            cli->ucsi_last_cci = cci;
            if ((cci & UCSI_CCI_BUSY) != 0U) {
                return;
            }
            uint32_t conn = UCSI_CCI_CONNECTOR(cci);
            if (conn != 0U && conn <= 3U) {
                uint8_t cstat_raw[16];
                uint32_t cci2 = 0U;
                memset(cstat_raw, 0, sizeof(cstat_raw));
                int rc = bm_ucsi_handle_conn_change(cli, conn, cstat_raw, sizeof(cstat_raw), &cci2);
                uint32_t cstat = (rc == 0) ? bm_rd_le32(cstat_raw) : 0U;
                if (rc == 0 && conn == 1U) cli->ucsi_last_conn_stat = cstat;
                char msg[144];
                bm_snprintf(msg, sizeof(msg) - 1U,
                            "[UCSI] conn%u change cci=0x%08x rc=%d status=0x%08x (acked)\r\n",
                            (unsigned)conn, (unsigned)cci, rc, (unsigned)cstat);
                msg[sizeof(msg) - 1U] = 0;
                bm_log(cli, msg);
            } else if ((cci & (UCSI_CCI_COMMAND_COMPLETE | UCSI_CCI_ERROR)) != 0U) {
                (void)bm_ucsi_ack_bits(cli, UCSI_ACK_COMMAND_COMPLETE);
            }
        }
    }
}

int bm_req_prop(BM_CLIENT *cli, uint32_t opcode, uint32_t property, uint32_t value, uint32_t *out_val) {
    uint8_t req[24];
    bm_write_hdr(req, opcode);
    bm_wr_le32(req + 12, 0U);       /* battery = 0 */
    bm_wr_le32(req + 16, property); /* wire property ID */
    bm_wr_le32(req + 20, value);
    return bm_transact(cli, req, sizeof(req), opcode, 1, property, 1000U, out_val, NULL, 0U, NULL);
}

int bm_req_xm_vdm(BM_CLIENT *cli, uint32_t opcode, uint32_t property,
                  const uint8_t in_be16[16], uint8_t out_be16[16]) {
    /* Exact struct qcom_battmgr_xiaomi_vdm_request (32 bytes, NO battery field) */
    uint8_t req[32];
    memset(req, 0, sizeof(req));
    bm_write_hdr(req, opcode);
    bm_wr_le32(req + 12, property);
    if (in_be16) {
        bm_vdm_pack_be16_to_wire(in_be16, req + 16);
    }

    uint8_t raw[32];
    uint32_t dlen = 0U;
    memset(raw, 0, sizeof(raw));
    int rc = bm_transact(cli, req, sizeof(req), opcode, 1, property, 1500U, NULL, raw, sizeof(raw), &dlen);
    if (rc != 0) return rc;
    if (out_be16) {
        if (dlen < 16U) return -6;
        bm_vdm_unpack_wire_to_be16(raw, out_be16);
    }
    return 0;
}

int bm_req_xm_digest(BM_CLIENT *cli, uint32_t opcode, uint8_t slave,
                     const uint8_t in_digest[32], uint8_t out_digest[32]) {
    /* Exact struct qcom_battmgr_xiaomi_digest_request (52 bytes, NO battery field) */
    uint8_t req[52];
    memset(req, 0, sizeof(req));
    bm_write_hdr(req, opcode);
    bm_wr_le32(req + 12, XM_BATT_VERIFY_DIGEST);
    if (in_digest) {
        memcpy(req + 16, in_digest, 32U);
    }
    req[48] = slave ? 1U : 0U;

    uint8_t raw[32];
    uint32_t dlen = 0U;
    memset(raw, 0, sizeof(raw));
    int rc = bm_transact(cli, req, sizeof(req), opcode, 1, XM_BATT_VERIFY_DIGEST, 1500U, NULL, raw, sizeof(raw), &dlen);
    if (rc != 0) return rc;
    if (out_digest) {
        if (dlen < 32U) return -6;
        memcpy(out_digest, raw, 32U);
    }
    return 0;
}

int bm_set_keyboard_plugin(BM_CLIENT *cli, int attached) {
    return bm_req_prop(cli, BATTMGR_XM_PROPERTY_SET, XM_BATT_KEYBOARD_PLUGIN, attached ? 1U : 0U, NULL);
}

/* ============================================================================
 * Mainline XIAOMI_BATTMGR_SM8550 Full Telemetry Poll
 * ========================================================================== */
int bm_poll_snapshot(BM_CLIENT *cli, WINSHENG_BATTMGR_SNAPSHOT *snap, int include_slow) {
    if (!cli || !snap) return -1;

    WINSHENG_BATTMGR_SNAPSHOT cur = *snap;
    cur.Magic   = WINSHENG_BATTMGR_MAGIC;
    cur.Version = WINSHENG_BATTMGR_VERSION;

    uint32_t v = 0U;
    int got_any = 0;

    /* 1. Core battery status & presence */
    if (bm_req_prop(cli, BATTMGR_BAT_PROPERTY_GET, XM_WIRE_BATT_STATUS, 0U, &v) == 0) {
        cur.BattStatus = v;
        cur.ValidMask |= WINSHENG_BM_VALID_STATUS;
        got_any = 1;
    }
    if (bm_req_prop(cli, BATTMGR_BAT_PROPERTY_GET, XM_WIRE_BATT_PRESENT, 0U, &v) == 0) {
        cur.Present = (v != 0U) ? 1U : 0U;
        got_any = 1;
    } else if (got_any) {
        cur.Present = 1U;
    }

    /* 2. Exact mainline dual fuel gauge capacity (FG1_RM/FCC + FG2_RM/FCC) with BATT_CAPACITY fallback */
    uint32_t fg1_rm = 0U, fg1_fcc = 0U, fg2_rm = 0U, fg2_fcc = 0U;
    int fg_ok = (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_FG1_RM,  0U, &fg1_rm)  == 0 &&
                 bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_FG1_FCC, 0U, &fg1_fcc) == 0 &&
                 bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_FG2_RM,  0U, &fg2_rm)  == 0 &&
                 bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_FG2_FCC, 0U, &fg2_fcc) == 0 &&
                 ((uint64_t)fg1_fcc + (uint64_t)fg2_fcc) > 0ULL);

    uint32_t cap_x100 = 0U;
    int cap_ok = (bm_req_prop(cli, BATTMGR_BAT_PROPERTY_GET, XM_WIRE_BATT_CAPACITY, 0U, &cap_x100) == 0);

    if (fg_ok) {
        cur.Fg1RmMah  = fg1_rm;
        cur.Fg1FccMah = fg1_fcc;
        cur.Fg2RmMah  = fg2_rm;
        cur.Fg2FccMah = fg2_fcc;
        cur.Percent   = bm_compute_dual_fg_percent(fg1_rm, fg1_fcc, fg2_rm, fg2_fcc, cap_x100, 1);
        cur.ValidMask |= (WINSHENG_BM_VALID_SOC | WINSHENG_BM_VALID_FG12);
        got_any = 1;
    } else if (cap_ok) {
        cur.Percent = bm_compute_dual_fg_percent(0U, 0U, 0U, 0U, cap_x100, 0);
        cur.ValidMask |= WINSHENG_BM_VALID_SOC;
        got_any = 1;
    }

    /* 3. Voltage (uV -> mV), Current (-uA -> mA, mainline negated), Temperature (hundredths C) */
    if (bm_req_prop(cli, BATTMGR_BAT_PROPERTY_GET, XM_WIRE_BATT_VOLT_NOW, 0U, &v) == 0) {
        cur.VoltageMv = v / 1000U;
        cur.ValidMask |= WINSHENG_BM_VALID_VOLT;
        got_any = 1;
    }
    if (bm_req_prop(cli, BATTMGR_BAT_PROPERTY_GET, XM_WIRE_BATT_CURR_NOW, 0U, &v) == 0) {
        int32_t raw_ua = (int32_t)v;
        if (raw_ua != (int32_t)0x80000000U) {
            /* Mainline XIAOMI_BATTMGR_SM8550: firmware reports discharge positive; negate for charge-positive */
            cur.CurrentMa = -(raw_ua / 1000);
            cur.ValidMask |= WINSHENG_BM_VALID_CURR;
            got_any = 1;
        }
    }
    if (bm_req_prop(cli, BATTMGR_BAT_PROPERTY_GET, XM_WIRE_BATT_TEMP, 0U, &v) == 0) {
        int32_t t100 = (int32_t)v;
        if (t100 >= -4000 && t100 <= 9000) {
            cur.TempC_x100 = t100;
            cur.ValidMask |= WINSHENG_BM_VALID_TEMP;
            got_any = 1;
        }
    }

    /* 4. Time to empty / full & charge counter */
    if (bm_req_prop(cli, BATTMGR_BAT_PROPERTY_GET, XM_WIRE_BATT_TTE_AVG, 0U, &v) == 0) {
        cur.TimeToEmptySec = (v > 0U && v < 100U * 3600U) ? v : 0U;
        cur.ValidMask |= WINSHENG_BM_VALID_TIME;
    }
    if (bm_req_prop(cli, BATTMGR_BAT_PROPERTY_GET, XM_WIRE_BATT_TTF_AVG, 0U, &v) == 0) {
        cur.TimeToFullSec = (v > 0U && v < 100U * 3600U) ? v : 0U;
    }
    if (bm_req_prop(cli, BATTMGR_BAT_PROPERTY_GET, XM_WIRE_BATT_CHG_COUNTER, 0U, &v) == 0) {
        cur.ChargeCounterMah = v / 1000U;
    }

    /* 5. Slow-changing battery metadata (design, full, cycles) */
    if (include_slow || !(cur.ValidMask & WINSHENG_BM_VALID_DESIGN_FULL)) {
        uint32_t des = 0U, ful = 0U;
        int d_ok = (bm_req_prop(cli, BATTMGR_BAT_PROPERTY_GET, XM_WIRE_BATT_CHG_FULL_DESIGN, 0U, &des) == 0);
        int f_ok = (bm_req_prop(cli, BATTMGR_BAT_PROPERTY_GET, XM_WIRE_BATT_CHG_FULL,        0U, &ful) == 0);
        if (d_ok && des > 0U) cur.DesignMah = des / 1000U;
        if (f_ok && ful > 0U) cur.FullMah   = ful / 1000U;
        if (d_ok || f_ok) cur.ValidMask |= WINSHENG_BM_VALID_DESIGN_FULL;
        if (bm_req_prop(cli, BATTMGR_BAT_PROPERTY_GET, XM_WIRE_BATT_CYCLE_COUNT, 0U, &v) == 0) {
            cur.CycleCount = v;
            cur.ValidMask |= WINSHENG_BM_VALID_CYCLES;
        }
    }

    /* 6. USB supply properties (mainline a250ac62: NEVER force BM_USB_INPUT_CURR_LIMIT
     *    over battmgr; let ADSP charger_pd + UCSI manage Type-C / PD / MiPPS ICL cleanly) */
    if (bm_req_prop(cli, BATTMGR_USB_PROPERTY_GET, BM_USB_ONLINE, 0U, &v) == 0) {
        cur.UsbOnline = (v != 0U) ? 1U : 0U;
        cur.ValidMask |= WINSHENG_BM_VALID_USB;
        got_any = 1;
    }
    if (bm_req_prop(cli, BATTMGR_USB_PROPERTY_GET, BM_USB_TYPE, 0U, &v) == 0) cur.UsbType = v;
    if (bm_req_prop(cli, BATTMGR_USB_PROPERTY_GET, BM_USB_ADAP_TYPE, 0U, &v) == 0) cur.UsbAdapType = v;
    if (bm_req_prop(cli, BATTMGR_USB_PROPERTY_GET, BM_USB_VOLT_NOW, 0U, &v) == 0) cur.UsbVoltageMv = v / 1000U;
    if (bm_req_prop(cli, BATTMGR_USB_PROPERTY_GET, BM_USB_CURR_NOW, 0U, &v) == 0) cur.UsbCurrentMa = v / 1000U;
    if (bm_req_prop(cli, BATTMGR_USB_PROPERTY_GET, BM_USB_CURR_MAX, 0U, &v) == 0) cur.UsbCurrentMaxMa = v / 1000U;
    if (bm_req_prop(cli, BATTMGR_USB_PROPERTY_GET, BM_USB_INPUT_CURR_LIMIT, 0U, &v) == 0) cur.UsbInputLimitMa = v / 1000U;
    if (bm_req_prop(cli, BATTMGR_USB_PROPERTY_GET, BM_USB_MOISTURE_DET_EN, 0U, &v) == 0) cli->usb_moisture_en = v;
    if (bm_req_prop(cli, BATTMGR_USB_PROPERTY_GET, BM_USB_MOISTURE_DET_STS, 0U, &v) == 0) cli->usb_moisture_sts = v;

    /* 7. Xiaomi fast-charge / MiPPS / charge-pump / auth telemetry */
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_REAL_TYPE, 0U, &v) == 0) {
        cur.RealType = v;
        cur.ValidMask |= WINSHENG_BM_VALID_XM_FASTCHG;
    }
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_POWER_MAX, 0U, &v) == 0) cur.PowerMaxW = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_QUICK_CHARGE_TYPE, 0U, &v) == 0) cur.QuickChargeType = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_AUTHENTIC, 0U, &v) == 0) cur.Authentic = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_SLAVE_AUTHENTIC, 0U, &v) == 0) cur.SlaveAuthentic = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_PD_VERIFED, 0U, &v) == 0) cur.PdVerified = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_FASTCHGMODE, 0U, &v) == 0) cur.FastchgMode = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_ADAPTER_ID, 0U, &v) == 0) cur.AdapterId = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_ADAPTER_SVID, 0U, &v) == 0) cur.AdapterSvid = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_PDO2, 0U, &v) == 0) cur.Pdo2 = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_APDO_MAX, 0U, &v) == 0) cur.ApdoMax = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_BQ2597X_BUS_VOLTAGE, 0U, &v) == 0) cli->bq_vbus_mv = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_BQ2597X_BUS_CURRENT, 0U, &v) == 0) cli->bq_ibus_ma = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_BQ2597X_SLAVE_BUS_CURR, 0U, &v) == 0) cli->bq_sibus_ma = v;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_INPUT_SUSPEND, 0U, &v) == 0) cli->input_suspend = v;

    if (!got_any) return -1;

    cli->seq++;
    cur.Seq = cli->seq;
    *snap = cur;
    return 0;
}

/* ============================================================================
 * Mainline Dual Fuel Gauge HMAC-SHA256 Authentication (FG1 slave=0, FG2 slave=1)
 * ========================================================================== */
static int bm_verify_single_fg(BM_CLIENT *cli, uint8_t slave) {
    uint32_t auth_prop = slave ? XM_BATT_SLAVE_AUTHENTIC : XM_BATT_AUTHENTIC;
    uint32_t cur = 0U;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, auth_prop, 0U, &cur) == 0 && cur == 1U) {
        return 1;
    }

    for (uint32_t attempt = 1U; attempt <= 10U && !bm_is_stopping(cli); attempt++) {
        uint8_t challenge[32];
        uint8_t bq_digest[32];
        uint8_t exp0[32], exp1[32];

        if (cli->ops.rand_bytes) {
            cli->ops.rand_bytes(cli->ops.ctx, challenge, sizeof(challenge));
        } else {
            for (size_t i = 0; i < sizeof(challenge); i++) challenge[i] = (uint8_t)(0xA5U ^ (i * 17U + attempt));
        }

        if (bm_req_xm_digest(cli, BATTMGR_XM_PROPERTY_SET, slave, challenge, NULL) != 0) {
            if (cli->ops.sleep_ms) cli->ops.sleep_ms(cli->ops.ctx, 200U);
            continue;
        }
        /* Mainline xiaomi-mipps-auth.py:536: 1.4s fuel gauge hardware SHA256 settle */
        if (cli->ops.sleep_ms) cli->ops.sleep_ms(cli->ops.ctx, 1400U);
        if (bm_is_stopping(cli)) return 0;

        memset(bq_digest, 0, sizeof(bq_digest));
        if (bm_req_xm_digest(cli, BATTMGR_XM_PROPERTY_GET, slave, NULL, bq_digest) != 0) {
            if (cli->ops.sleep_ms) cli->ops.sleep_ms(cli->ops.ctx, 200U);
            continue;
        }

        bm_hmac_sha256(kFgKeys[0], 32U, challenge, 32U, exp0);
        bm_hmac_sha256(kFgKeys[1], 32U, challenge, 32U, exp1);
        int ok = (memcmp(bq_digest, exp0, 32U) == 0) || (memcmp(bq_digest, exp1, 32U) == 0);
        (void)bm_req_prop(cli, BATTMGR_XM_PROPERTY_SET, auth_prop, ok ? 1U : 0U, NULL);
        if (ok) {
            char msg[96];
            bm_snprintf(msg, sizeof(msg) - 1U, "[MIPPS] FG%u digest verified OK (attempt %u)\r\n",
                        (unsigned)(slave + 1U), (unsigned)attempt);
            msg[sizeof(msg) - 1U] = 0;
            bm_log(cli, msg);
            return 1;
        }
        if (cli->ops.sleep_ms) cli->ops.sleep_ms(cli->ops.ctx, 200U);
    }

    {
        char msg[96];
        bm_snprintf(msg, sizeof(msg) - 1U, "[MIPPS] FG%u digest verification FAILED after 10 attempts\r\n",
                    (unsigned)(slave + 1U));
        msg[sizeof(msg) - 1U] = 0;
        bm_log(cli, msg);
    }
    return 0;
}

int bm_verify_fuel_gauges(BM_CLIENT *cli, int *out_auth0, int *out_auth1) {
    uint32_t pre0 = 0U, pre1 = 0U;
    (void)bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_AUTHENTIC, 0U, &pre0);
    (void)bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_SLAVE_AUTHENTIC, 0U, &pre1);

    int a0 = bm_verify_single_fg(cli, 0U);
    int a1 = bm_verify_single_fg(cli, 1U);
    if (out_auth0) *out_auth0 = a0;
    if (out_auth1) *out_auth1 = a1;

    if (a0 && a1) {
        cli->fg_auth_done = 1;
        /* Mainline xiaomi-mipps-auth.py:575: 500ms settle after authenticating fuel gauges */
        if ((pre0 != 1U || pre1 != 1U) && cli->ops.sleep_ms) {
            cli->ops.sleep_ms(cli->ops.ctx, 500U);
        }
        return 0;
    }
    return -1;
}

/* ============================================================================
 * Mainline Xiaomi MiPPS 120W UVDM Charger Authentication
 * Matches ianchb/xiaomi-mipps-auth.py (--no-data-role-swap) + xiaomi-mipps-auth.nix
 * ========================================================================== */
static int bm_wait_uvdm_state(BM_CLIENT *cli, uint32_t expected, uint32_t timeout_ms) {
    uint64_t start = cli->ops.now_ms ? cli->ops.now_ms(cli->ops.ctx) : 0ULL;
    uint32_t elapsed = 0U;
    while (elapsed < timeout_ms && !bm_is_stopping(cli)) {
        uint32_t st = 0xFFFFFFFFU;
        if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_UVDM_STATE, 0U, &st) == 0 && st == expected) {
            return 0;
        }
        if (cli->ops.sleep_ms) cli->ops.sleep_ms(cli->ops.ctx, 20U);
        if (cli->ops.now_ms) {
            uint64_t now = cli->ops.now_ms(cli->ops.ctx);
            elapsed = (now >= start) ? (uint32_t)(now - start) : timeout_ms;
        } else {
            elapsed += 20U;
        }
    }
    return -60;
}

static int bm_send_vdm_scalar(BM_CLIENT *cli, uint32_t cmd, uint32_t prop,
                              uint32_t val, int wait_state, uint32_t timeout_ms, uint32_t settle_ms) {
    int rc = bm_req_prop(cli, BATTMGR_XM_PROPERTY_SET, prop, val, NULL);
    if (rc != 0) return rc;
    if (wait_state) {
        rc = bm_wait_uvdm_state(cli, cmd, timeout_ms);
        if (rc != 0) return rc;
    }
    if (settle_ms > 0U && cli->ops.sleep_ms) {
        cli->ops.sleep_ms(cli->ops.ctx, settle_ms);
    }
    return 0;
}

static int bm_send_vdm_block(BM_CLIENT *cli, uint32_t cmd, uint32_t prop,
                             const uint8_t be16[16], uint32_t timeout_ms, uint32_t settle_ms) {
    int rc = bm_req_xm_vdm(cli, BATTMGR_XM_PROPERTY_SET, prop, be16, NULL);
    if (rc != 0) return rc;
    rc = bm_wait_uvdm_state(cli, cmd, timeout_ms);
    if (rc != 0) return rc;
    if (settle_ms > 0U && cli->ops.sleep_ms) {
        cli->ops.sleep_ms(cli->ops.ctx, settle_ms);
    }
    return 0;
}

static int bm_mipps_is_complete(BM_CLIENT *cli, uint32_t *out_power_max) {
    uint32_t pdv = 0U, fcm = 0U, pmax = 0U;
    (void)bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_PD_VERIFED, 0U, &pdv);
    (void)bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_FASTCHGMODE, 0U, &fcm);
    if (out_power_max) {
        (void)bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_POWER_MAX, 0U, &pmax);
        *out_power_max = pmax;
    }
    return (pdv == 1U && fcm == 1U) ? 1 : 0;
}

/* Single attempt of the exact MiPPS VDM handshake.
 * Returns: 1 = authenticated (pd_auth=1), 0 = unsupported/skipped cleanly, -1 = retryable error */
static int bm_mipps_attempt_once(BM_CLIENT *cli, int fixed_seed_index, int *out_pd_auth, int *out_terminal) {
    if (out_pd_auth) *out_pd_auth = 0;
    if (out_terminal) *out_terminal = 0;

    /* 1. Check USB still online */
    uint32_t online = 0U;
    if (bm_req_prop(cli, BATTMGR_USB_PROPERTY_GET, BM_USB_ONLINE, 0U, &online) != 0 || online == 0U) {
        if (out_terminal) *out_terminal = 1;
        return 0;
    }

    /* 2. Already completed VDM state 6/7 -> ensure dual FG auth and return */
    uint32_t uvdm_st = 0U;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_UVDM_STATE, 0U, &uvdm_st) == 0 &&
        (uvdm_st == 6U || uvdm_st == 7U)) {
        int a0 = 0, a1 = 0;
        (void)bm_verify_fuel_gauges(cli, &a0, &a1);
        uint32_t pdv = 0U;
        (void)bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_PD_VERIFED, 0U, &pdv);
        if (out_pd_auth) *out_pd_auth = (pdv == 1U) ? 1 : 0;
        return (pdv == 1U) ? 1 : 0;
    }

    /* 3. Wait up to 2s for real_type != Unknown */
    uint32_t real_type = 0U;
    {
        uint64_t t0 = cli->ops.now_ms ? cli->ops.now_ms(cli->ops.ctx) : 0ULL;
        uint32_t el = 0U;
        while (el < 2000U && !bm_is_stopping(cli)) {
            if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_REAL_TYPE, 0U, &real_type) == 0 && real_type != 0U) {
                break;
            }
            if (cli->ops.sleep_ms) cli->ops.sleep_ms(cli->ops.ctx, 50U);
            if (cli->ops.now_ms) {
                uint64_t now = cli->ops.now_ms(cli->ops.ctx);
                el = (now >= t0) ? (uint32_t)(now - t0) : 2000U;
            } else {
                el += 50U;
            }
        }
    }

    /* 4. Check pdo2 (xiaomi-mipps-auth.py:500-505,662-664): pdo2 == 0 -> no source PDO for MiPPS */
    uint32_t pdo2 = 0U;
    if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_PDO2, 0U, &pdo2) == 0 && pdo2 == 0U) {
        if (real_type == WINSHENG_USB_TYPE_SDP || real_type == WINSHENG_USB_TYPE_CDP) {
            /* Plain PC/host USB port with no PD source PDO */
            if (out_terminal) *out_terminal = 1;
        }
        return -1;
    }

    /* 5. Ensure both fuel gauges (FG1 + FG2) are HMAC-SHA256 authenticated */
    {
        int a0 = 0, a1 = 0;
        if (bm_verify_fuel_gauges(cli, &a0, &a1) != 0) {
            return -1;
        }
    }

    /* 6. Choose seed index 0..9 */
    uint32_t seed_idx = 0U;
    if (fixed_seed_index >= 0 && fixed_seed_index < 10) {
        seed_idx = (uint32_t)fixed_seed_index;
    } else {
        uint8_t rb = 0U;
        if (cli->ops.rand_bytes) cli->ops.rand_bytes(cli->ops.ctx, &rb, 1U);
        seed_idx = (uint32_t)(rb % 10U);
    }

    /* 7. VDM commands 1, 2, 3, 4 (exact settle timings from xiaomi-mipps-auth.py:54-61,668-672) */
    if (bm_send_vdm_scalar(cli, 1U, XM_BATT_VDM_CMD_CHARGER_VERSION, 0U, 1, 3000U, 5U) != 0) return -1;
    if (bm_send_vdm_scalar(cli, 2U, XM_BATT_VDM_CMD_CHARGER_VOLTAGE, 0U, 1, 3000U, 5U) != 0) return -1;
    if (bm_send_vdm_scalar(cli, 3U, XM_BATT_VDM_CMD_CHARGER_TEMP,    0U, 1, 3000U, 5U) != 0) return -1;
    if (bm_send_vdm_block(cli,  4U, XM_BATT_VDM_CMD_SESSION_SEED, kMippsSeeds[seed_idx], 3000U, 500U) != 0) return -1;

    /* 8. VDM command 5: send 16-byte random challenge, wait state 5 + 500ms, read 16-byte auth */
    uint8_t challenge[16];
    if (cli->ops.rand_bytes) {
        cli->ops.rand_bytes(cli->ops.ctx, challenge, sizeof(challenge));
    } else {
        for (size_t i = 0; i < 16U; i++) challenge[i] = (uint8_t)(0x5AU ^ (i * 13U));
    }
    if (bm_send_vdm_block(cli, 5U, XM_BATT_VDM_CMD_AUTHENTICATION, challenge, 3000U, 500U) != 0) return -1;

    uint8_t charger_auth[16];
    memset(charger_auth, 0, sizeof(charger_auth));
    if (bm_req_xm_vdm(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_VDM_CMD_AUTHENTICATION, NULL, charger_auth) != 0) {
        return -1;
    }

    /* 9. Detect non-zero adapter_id (up to 3s) */
    uint32_t adapter_id = 0U;
    {
        uint64_t t0 = cli->ops.now_ms ? cli->ops.now_ms(cli->ops.ctx) : 0ULL;
        uint32_t el = 0U;
        while (el < 3000U && !bm_is_stopping(cli)) {
            if (bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_ADAPTER_ID, 0U, &adapter_id) == 0 && adapter_id != 0U) {
                break;
            }
            if (cli->ops.sleep_ms) cli->ops.sleep_ms(cli->ops.ctx, 50U);
            if (cli->ops.now_ms) {
                uint64_t now = cli->ops.now_ms(cli->ops.ctx);
                el = (now >= t0) ? (uint32_t)(now - t0) : 3000U;
            } else {
                el += 50U;
            }
        }
    }
    if (adapter_id == 0U) {
        if (out_terminal) *out_terminal = 1;
        return 0;
    }

    /* 10. Compute HMAC-SHA256(KEYS[seed_idx], challenge[16] || adapter_id_be[4]) */
    uint8_t hmac_in[20];
    uint8_t digest[32];
    memcpy(hmac_in, challenge, 16U);
    bm_wr_be32(hmac_in + 16, adapter_id);
    bm_hmac_sha256(kMippsKeys[seed_idx], 32U, hmac_in, sizeof(hmac_in), digest);

    int pd_auth = (memcmp(charger_auth, digest, 16U) == 0) ? 1 : 0;

    /* 11. VDM cmd 6 (verified), optional cmd 8 (reverse auth = digest[16..31]), cmd 7 (remove comp), set pd_verifed */
    (void)bm_send_vdm_scalar(cli, 6U, XM_BATT_VDM_CMD_VERIFIED, pd_auth ? 1U : 0U, 0, 3000U, 100U);
    int rev_ok = 0;
    if (pd_auth) {
        if (bm_send_vdm_block(cli, 8U, XM_BATT_VDM_CMD_REVERSE_AUTHEN, digest + 16, 3000U, 0U) == 0) {
            rev_ok = 1;
        }
    }
    (void)bm_send_vdm_scalar(cli, 7U, XM_BATT_VDM_CMD_REMOVE_COMP, pd_auth ? 1U : 0U, 0, 3000U, 100U);
    (void)bm_req_prop(cli, BATTMGR_XM_PROPERTY_SET, XM_BATT_PD_VERIFED, pd_auth ? 1U : 0U, NULL);

    {
        uint32_t pmax = 0U, fcm = 0U;
        (void)bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_POWER_MAX, 0U, &pmax);
        (void)bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_FASTCHGMODE, 0U, &fcm);
        char msg[160];
        bm_snprintf(msg, sizeof(msg) - 1U,
                    "[MIPPS] seed=%u aid=%08x pd_auth=%d rev=%d fastchg=%u pmax=%uW rtype=%u pdo2=%08x\r\n",
                    (unsigned)seed_idx, (unsigned)adapter_id, pd_auth, rev_ok,
                    (unsigned)fcm, (unsigned)pmax, (unsigned)real_type, (unsigned)pdo2);
        msg[sizeof(msg) - 1U] = 0;
        bm_log(cli, msg);
    }

    if (out_pd_auth) *out_pd_auth = pd_auth;
    return pd_auth ? 1 : -1;
}

int bm_run_mipps_auth(BM_CLIENT *cli, int fixed_seed_index, int *out_pd_auth, uint32_t *out_power_max) {
    if (out_pd_auth) *out_pd_auth = 0;
    if (out_power_max) *out_power_max = 0U;
    if (!cli) return -1;

    /* Exact match to modules/devices/sheng/xiaomi-mipps-auth.nix:
     *   max_attempts = 10, budget_seconds = 30, retry sleep = 1s */
    uint64_t budget_start = cli->ops.now_ms ? cli->ops.now_ms(cli->ops.ctx) : 0ULL;
    uint32_t pmax = 0U;

    for (uint32_t attempt = 1U; attempt <= 10U && !bm_is_stopping(cli); attempt++) {
        if (cli->ops.now_ms) {
            uint64_t now = cli->ops.now_ms(cli->ops.ctx);
            if (now >= budget_start && (now - budget_start) >= 30000ULL) {
                bm_log(cli, "[MIPPS] stopped: 30s budget elapsed\r\n");
                break;
            }
        }

        if (bm_mipps_is_complete(cli, &pmax)) {
            /* Ensure dual FG auth even if charger was already verified from UEFI/prior boot */
            int a0 = 0, a1 = 0;
            (void)bm_verify_fuel_gauges(cli, &a0, &a1);
            if (out_pd_auth) *out_pd_auth = 1;
            if (out_power_max) *out_power_max = pmax;
            {
                char msg[96];
                bm_snprintf(msg, sizeof(msg) - 1U, "[MIPPS] already active (pmax=%uW, fg=%d/%d)\r\n",
                            (unsigned)pmax, a0, a1);
                msg[sizeof(msg) - 1U] = 0;
                bm_log(cli, msg);
            }
            return 0;
        }

        int pd_auth = 0, terminal = 0;
        int rc = bm_mipps_attempt_once(cli, fixed_seed_index, &pd_auth, &terminal);
        if (bm_mipps_is_complete(cli, &pmax) || rc == 1) {
            if (out_pd_auth) *out_pd_auth = 1;
            if (out_power_max) *out_power_max = pmax;
            return 0;
        }
        if (terminal) {
            /* Cleanly skip non-MiPPS / PC USB ports after brief settle */
            if (attempt >= 3U) {
                bm_log(cli, "[MIPPS] skipped: non-MiPPS or USB host port\r\n");
                return 0;
            }
        }
        if (cli->ops.sleep_ms) cli->ops.sleep_ms(cli->ops.ctx, 1000U);
    }

    (void)bm_req_prop(cli, BATTMGR_XM_PROPERTY_GET, XM_BATT_POWER_MAX, 0U, &pmax);
    if (out_power_max) *out_power_max = pmax;
    return -1;
}
