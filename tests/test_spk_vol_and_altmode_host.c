/*
 * Host ASan+UBSan unit test for:
 *   1. CS35L43 Digital Volume mapping (-102.0..0.0 dB, 0.125 dB/step, 0x4CF MUTE)
 *      1:1 parity with Linux mainline sound/soc/codecs/cs35l41.c
 *   2. PMIC GLink Alt-Mode PAN (owner 32780):
 *      - delayed opt-in ALTMODE_PAN_EN (4000ms)
 *      - USBC_NOTIFY_IND (0x16) & USBC_SC8180X_NOTIFY_IND (0x13) decode
 *      - 32-bit \\Callback\\WinShengDpAltMode packing & ALTMODE_PAN_ACK
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/qcom_lpass_proto.h"
#include "../src/qcom_battmgr_mipps.h"

static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void test_cs35l43_volume_mapping(void) {
    /* Muted always returns exact CS35L43 hardware MUTE (HPF_EN | 0x4CF<<3 | 4ms soft ramp = 0xA67C) */
    assert(QCOMAUD_CS35L43_AMP_CTRL_MUTE == 0xA67CU);
    assert(qcomaud_cs35l43_amp_ctrl(0, 1) == 0xA67CU);
    assert(qcomaud_cs35l43_amp_ctrl(-24 * 65536, 1) == 0xA67CU);
    assert(qcomaud_cs35l43_amp_ctrl(-102 * 65536, 1) == 0xA67CU);

    /* <= -102.0 dB (0% slider) hardware-mutes to 0x4CF << 3 */
    assert(qcomaud_cs35l43_amp_ctrl(-102 * 65536, 0) == 0xA67CU);
    assert(qcomaud_cs35l43_amp_ctrl(-120 * 65536, 0) == 0xA67CU);

    /* 0.0 dB & > 0.0 dB clamp to exact 0.0 dB (vol11 = 0x000, reg = 0x8004) */
    assert(qcomaud_cs35l43_amp_ctrl(0, 0) == 0x8004U);
    assert(qcomaud_cs35l43_amp_ctrl(12 * 65536, 0) == 0x8004U);

    /* -0.125 dB -> step -1 -> 0x7FF << 3 | 0x8004 */
    assert(qcomaud_cs35l43_amp_ctrl(-8192, 0) == (0x8004U | (0x7FFU << 3)));

    /* -101.9375 dB -> rounds to step -816 -> 0x4D0 << 3 | 0x8004 (exact Linux cs35l41.c -102.00 dB code) */
    assert(qcomaud_cs35l43_amp_ctrl(-816 * 8192 + 4096, 0) == (0x8004U | (0x4D0U << 3)));

    /* -101.875 dB -> step -815 -> 0x4D1 << 3 | 0x8004 */
    assert(qcomaud_cs35l43_amp_ctrl(-815 * 8192, 0) == (0x8004U | (0x4D1U << 3)));

    /* Exhaustive sweep over all 816 unmuted steps (-101.875 .. 0.000 dB) */
    int prev_signed = -817;
    for (int step = -815; step <= 0; step++) {
        int32_t q16 = step * 8192;
        uint32_t reg = qcomaud_cs35l43_amp_ctrl(q16, 0);
        assert((reg & 0x8007U) == 0x8004U);
        int32_t vol11 = (int32_t)((reg >> 3) & 0x7FFU);
        if (vol11 >= 1024) vol11 -= 2048;
        assert(vol11 == step);
        assert(vol11 > prev_signed);
        prev_signed = vol11;
    }

    printf("PASS: test_cs35l43_volume_mapping (all 817 CS35L43 codes verified 1:1 with cs35l41.c)\n");
}

typedef struct {
    int      pan_en_count;
    int      pan_ack_count;
    uint32_t last_ack_port;
    int      cb_count;
    uint32_t cb_packed[8];
    uint64_t now_ms;
} MOCK_PAN;

static int mock_send(void *ctx, const uint8_t *buf, uint32_t len) {
    MOCK_PAN *m = (MOCK_PAN *)ctx;
    if (len >= 24U) {
        uint32_t owner  = rd_le32(buf + 0);
        uint32_t opcode = rd_le32(buf + 8);
        if (owner == PMIC_GLINK_OWNER_USBC_PAN && opcode == USBC_CMD_WRITE_REQ) {
            uint32_t cmd = rd_le32(buf + 12);
            uint32_t arg = rd_le32(buf + 16);
            if (cmd == ALTMODE_PAN_EN) {
                assert(arg == 0U);
                m->pan_en_count++;
            } else if (cmd == ALTMODE_PAN_ACK) {
                m->pan_ack_count++;
                m->last_ack_port = arg;
            }
        }
    }
    return 0;
}

static uint64_t mock_now(void *ctx) {
    return ((MOCK_PAN *)ctx)->now_ms;
}

static void mock_on_altmode(void *ctx, uint32_t packed) {
    MOCK_PAN *m = (MOCK_PAN *)ctx;
    assert(m->cb_count < 8);
    m->cb_packed[m->cb_count++] = packed;
}

static void send_pan_write_ack(BM_CLIENT *cli, uint64_t now_ms) {
    uint8_t rsp[16];
    memset(rsp, 0, sizeof(rsp));
    wr_le32(rsp + 0, PMIC_GLINK_OWNER_USBC_PAN);
    wr_le32(rsp + 4, PMIC_GLINK_REQ_RESP);
    wr_le32(rsp + 8, USBC_CMD_WRITE_REQ);
    bm_reactor_on_packet(cli, rsp, sizeof(rsp), now_ms);
}

static void test_altmode_pan_ipc(void) {
    MOCK_PAN m;
    memset(&m, 0, sizeof(m));

    BM_IO_OPS ops;
    memset(&ops, 0, sizeof(ops));
    ops.ctx      = &m;
    ops.send_pkt = mock_send;
    ops.now_ms   = mock_now;

    BM_CLIENT cli;
    WINSHENG_BATTMGR_SNAPSHOT snap;
    memset(&snap, 0, sizeof(snap));

    bm_client_init(&cli, &ops);
    bm_reactor_enable_altmode_pan(&cli, 4000U, mock_on_altmode, &m);
    bm_reactor_start(&cli, 1000ULL);

    /* Before 4000ms settle delay (t=1000..4999): PAN_EN must NOT be sent */
    m.now_ms = 4999ULL;
    int upd = 0;
    uint32_t w = bm_reactor_tick(&cli, &snap, m.now_ms, 0, &upd);
    assert(m.pan_en_count == 0);
    assert(w <= 1U);

    /* At t=5000ms: PAN_EN sent once */
    m.now_ms = 5000ULL;
    (void)bm_reactor_tick(&cli, &snap, m.now_ms, 0, &upd);
    assert(m.pan_en_count == 1);
    send_pan_write_ack(&cli, m.now_ms);

    /* 1. SM8550 USBC_NOTIFY_IND (0x16): DP 4-lane Pin C, normal orientation (wire=0->1), HPD=1, IRQ=0 */
    uint8_t ind[32];
    memset(ind, 0, sizeof(ind));
    wr_le32(ind + 0, PMIC_GLINK_OWNER_USBC_PAN);
    wr_le32(ind + 4, PMIC_GLINK_NOTIFY);
    wr_le32(ind + 8, ((uint32_t)USB_TYPEC_DP_SID << 16) | USBC_NOTIFY_IND);
    ind[12] = 0U; /* port 0 */
    ind[13] = 0U; /* wire_ori 0 -> NORMAL (1) */
    ind[14] = 2U; /* MUX_CTRL_STATE_DP4LN (2) */
    ind[20] = (uint8_t)(3U | (1U << 6)); /* pin=3 (C), hpd=1, irq=0 */
    bm_reactor_on_packet(&cli, ind, sizeof(ind), 5100ULL);
    assert(m.cb_count == 1);
    uint32_t p0 = m.cb_packed[0];
    assert(((p0 >> 24) & 0xFFU) == 0x5AU);
    assert((p0 & 0xFU) == 0U);          /* port 0 */
    assert(((p0 >> 4) & 0x3U) == 1U);   /* orientation NORMAL */
    assert(((p0 >> 6) & 0xFU) == 2U);   /* mux DP4LN */
    assert(((p0 >> 10) & 0x3FU) == 3U); /* pin C */
    assert(((p0 >> 16) & 1U) == 1U);    /* hpd=1 */
    assert(((p0 >> 17) & 1U) == 0U);    /* irq=0 */
    assert(p0 == WINSHENG_DP_ALTMODE_PACK(0, 1, 2, 3, 1, 0));

    (void)bm_reactor_tick(&cli, &snap, 5100ULL, 0, &upd);
    assert(m.pan_ack_count == 1);
    assert(m.last_ack_port == 0U);
    send_pan_write_ack(&cli, 5100ULL);

    /* 2. Reverse orientation (wire=1->2), USB3+DP 2-lane Pin D, HPD=1, IRQ=1 */
    ind[12] = 0U;
    ind[13] = 1U; /* wire_ori 1 -> REVERSE (2) */
    ind[14] = 3U; /* MUX_CTRL_STATE_USB3_DP (3) */
    ind[20] = (uint8_t)(4U | (1U << 6) | (1U << 7)); /* pin=4 (D), hpd=1, irq=1 */
    bm_reactor_on_packet(&cli, ind, sizeof(ind), 5200ULL);
    assert(m.cb_count == 2);
    assert(m.cb_packed[1] == WINSHENG_DP_ALTMODE_PACK(0, 2, 3, 4, 1, 1));
    (void)bm_reactor_tick(&cli, &snap, 5200ULL, 0, &upd);
    assert(m.pan_ack_count == 2);
    send_pan_write_ack(&cli, 5200ULL);

    /* 3. Disconnect (wire_ori=2->NONE(0), mux=0, hpd=0) */
    ind[13] = 2U;
    ind[14] = 0U;
    ind[20] = 0U;
    bm_reactor_on_packet(&cli, ind, sizeof(ind), 5300ULL);
    assert(m.cb_count == 3);
    assert(m.cb_packed[2] == WINSHENG_DP_ALTMODE_PACK(0, 0, 0, 0, 0, 0));
    (void)bm_reactor_tick(&cli, &snap, 5300ULL, 0, &upd);
    assert(m.pan_ack_count == 3);
    send_pan_write_ack(&cli, 5300ULL);

    /* 4. Legacy SC8180X USBC_SC8180X_NOTIFY_IND (0x13) */
    uint8_t ind13[24];
    memset(ind13, 0, sizeof(ind13));
    wr_le32(ind13 + 0, PMIC_GLINK_OWNER_USBC_PAN);
    wr_le32(ind13 + 4, PMIC_GLINK_NOTIFY);
    wr_le32(ind13 + 8, USBC_SC8180X_NOTIFY_IND);
    wr_le32(ind13 + 12, 0U | (1U << 8) | (2U << 16) | (5U << 24) | (1U << 30));
    bm_reactor_on_packet(&cli, ind13, sizeof(ind13), 5400ULL);
    assert(m.cb_count == 4);
    assert(m.cb_packed[3] == WINSHENG_DP_ALTMODE_PACK(0, 2, 2, 5, 1, 0));
    (void)bm_reactor_tick(&cli, &snap, 5400ULL, 0, &upd);
    assert(m.pan_ack_count == 4);
    assert(m.pan_en_count == 1); /* sent strictly once */

    printf("PASS: test_altmode_pan_ipc (delayed PAN_EN + USBC_NOTIFY_IND/SC8180X decode + IPC pack + PAN_ACK)\n");
}

static void test_dp_audio_helpers(void) {
    /* 1. AudioReach DP0 protocol IDs */
    assert(QCOMAUD_AR_MODULE_ID_DISPLAY_PORT_SINK == 0x07001069u);
    assert(QCOMAUD_AR_PARAM_ID_DISPLAY_PORT_INTF_CFG == 0x08001154u);

    /* 2. Alt-Mode HPD jack connected predicate */
    assert(qcomaud_dp_altmode_is_connected(0U) == 0);
    assert(qcomaud_dp_altmode_is_connected(WINSHENG_DP_ALTMODE_PACK(0, 0, 0, 0, 0, 0)) == 0);
    assert(qcomaud_dp_altmode_is_connected(WINSHENG_DP_ALTMODE_PACK(0, 1, 1, 0, 1, 0)) == 0); /* USB-only mux=1 */
    assert(qcomaud_dp_altmode_is_connected(WINSHENG_DP_ALTMODE_PACK(0, 1, 2, 3, 0, 0)) == 0); /* DP4LN but HPD=0 */
    assert(qcomaud_dp_altmode_is_connected(WINSHENG_DP_ALTMODE_PACK(0, 1, 2, 3, 1, 0)) == 1); /* DP4LN + HPD=1 */
    assert(qcomaud_dp_altmode_is_connected(WINSHENG_DP_ALTMODE_PACK(0, 2, 3, 4, 1, 1)) == 1); /* USB3+DP + HPD=1 */

    /* 3. Q16 dB -> Q15 gain conversion (unity, -6dB, -20dB, monotonic, mute) */
    assert(qcomaud_dp_vol_q16_to_q15(0, 0) == 32768u);
    assert(qcomaud_dp_vol_q16_to_q15(65536, 0) == 32768u);
    assert(qcomaud_dp_vol_q16_to_q15(0, 1) == 0u);
    assert(qcomaud_dp_vol_q16_to_q15(-102 * 65536, 0) == 0u);
    assert(qcomaud_dp_vol_q16_to_q15(-6 * 65536, 0) == 16423u);
    assert(qcomaud_dp_vol_q16_to_q15(-20 * 65536, 0) == 3277u);
    uint16_t prev = 0u;
    for (int db = -102; db <= 0; db++) {
        uint16_t g = qcomaud_dp_vol_q16_to_q15(db * 65536, 0);
        assert(g >= prev);
        prev = g;
    }

    /* 4. Stereo PCM16 scaling (unity bit-perfect, mute zero, half-scale) */
    uint8_t src[8] = { 0x00, 0x40, 0x00, 0xC0, 0xFF, 0x7F, 0x00, 0x80 }; /* +16384, -16384, +32767, -32768 */
    uint8_t dst[8];
    memset(dst, 0xAA, sizeof(dst));
    qcomaud_dp_scale_stereo_pcm16(dst, src, sizeof(src), 32768u, 32768u);
    assert(memcmp(dst, src, sizeof(src)) == 0);

    qcomaud_dp_scale_stereo_pcm16(dst, src, sizeof(src), 0u, 0u);
    for (size_t i = 0; i < sizeof(dst); i++) assert(dst[i] == 0u);

    qcomaud_dp_scale_stereo_pcm16(dst, src, sizeof(src), 16384u, 16384u);
    int16_t l0 = (int16_t)((uint16_t)dst[0] | ((uint16_t)dst[1] << 8));
    int16_t r0 = (int16_t)((uint16_t)dst[2] | ((uint16_t)dst[3] << 8));
    int16_t l1 = (int16_t)((uint16_t)dst[4] | ((uint16_t)dst[5] << 8));
    int16_t r1 = (int16_t)((uint16_t)dst[6] | ((uint16_t)dst[7] << 8));
    assert(l0 == 8192 && r0 == -8192 && l1 == 16383 && r1 == -16384);

    /* 5. DP0 silent keepalive policy */
    assert(qcomaud_dp_keepalive_should_hold(1, 0, 0, QCOMAUD_DP_IDLE_HOLD_INFINITE, 0ULL) == 1);
    assert(qcomaud_dp_keepalive_should_hold(1, 0, 0, QCOMAUD_DP_IDLE_HOLD_INFINITE, 99999999ULL) == 1);
    assert(qcomaud_dp_keepalive_should_hold(0, 0, 0, QCOMAUD_DP_IDLE_HOLD_INFINITE, 0ULL) == 0); /* unplugged */
    assert(qcomaud_dp_keepalive_should_hold(1, 1, 0, QCOMAUD_DP_IDLE_HOLD_INFINITE, 0ULL) == 0); /* display off */
    assert(qcomaud_dp_keepalive_should_hold(1, 0, 1, QCOMAUD_DP_IDLE_HOLD_INFINITE, 0ULL) == 0); /* teardown */
    assert(qcomaud_dp_keepalive_should_hold(1, 0, 0, 0U, 0ULL) == 0);                           /* disabled */
    assert(qcomaud_dp_keepalive_should_hold(1, 0, 0, 30U, 29999ULL) == 1);                      /* within 30s */
    assert(qcomaud_dp_keepalive_should_hold(1, 0, 0, 30U, 30000ULL) == 0);                      /* expired */

    printf("PASS: test_dp_audio_helpers (DP0 IDs + HPD predicate + Q15 volume + stereo PCM16 scaling + keepalive)\n");
}

int main(void) {
    test_cs35l43_volume_mapping();
    test_altmode_pan_ipc();
    test_dp_audio_helpers();
    printf("ALL QCOMAUDIO VOL + ALTMODE + DP AUDIO HOST TESTS PASSED!\n");
    return 0;
}
