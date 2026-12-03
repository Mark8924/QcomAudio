/*
 * test_battmgr_ucsi_host.c - Host ASan/UBSan unit tests for QcomAudio
 * mainline UCSI PPM state machine, Altmode PAN, dual-FG capacity & battmgr.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qcom_battmgr_mipps.h"

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd_le64(const uint8_t *p) {
    return (uint64_t)rd_le32(p) | ((uint64_t)rd_le32(p + 4) << 32);
}
static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}
static void wr_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

typedef struct MockPpm {
    uint64_t now_ms;
    uint16_t version;
    uint32_t cci;
    uint8_t  msg_in[32];
    int      awaiting_ack;
    int      ack_count;
    int      pan_en_count;
    int      pan_ack_count;
    int      reset_count;
    int      cmd_count;
    uint64_t cmds[32];
    uint8_t  rx_q[8][640];
    uint32_t rx_len[8];
    int      rx_head;
    int      rx_tail;
    int      strict_ack_violation;
} MockPpm;

static void mock_push_rx(MockPpm *m, const uint8_t *pkt, uint32_t len) {
    assert(len <= 640U);
    memcpy(m->rx_q[m->rx_tail], pkt, len);
    m->rx_len[m->rx_tail] = len;
    m->rx_tail = (m->rx_tail + 1) % 8;
}

static int mock_send(void *ctx, const uint8_t *buf, uint32_t len) {
    MockPpm *m = (MockPpm *)ctx;
    assert(len >= 12U);
    uint32_t owner  = rd_le32(buf + 0);
    uint32_t opcode = rd_le32(buf + 8);

    if (owner == PMIC_GLINK_OWNER_USBC_PAN && opcode == USBC_CMD_WRITE_REQ) {
        uint32_t cmd = rd_le32(buf + 12);
        if (cmd == ALTMODE_PAN_EN) m->pan_en_count++;
        if (cmd == ALTMODE_PAN_ACK) m->pan_ack_count++;
        uint8_t rsp[16];
        memset(rsp, 0, sizeof(rsp));
        wr_le32(rsp + 0, PMIC_GLINK_OWNER_USBC_PAN);
        wr_le32(rsp + 4, PMIC_GLINK_REQ_RESP);
        wr_le32(rsp + 8, USBC_CMD_WRITE_REQ);
        wr_le32(rsp + 12, 0U);
        mock_push_rx(m, rsp, sizeof(rsp));
        return 0;
    }

    if (owner == PMIC_GLINK_OWNER_USBC && opcode == UC_UCSI_READ_BUF_REQ) {
        uint32_t blen = (m->version >= 0x0200U) ? UCSI_BUF_V2_SIZE : UCSI_BUF_V1_SIZE;
        uint8_t rsp[12U + UCSI_BUF_V2_SIZE + 4U];
        memset(rsp, 0, sizeof(rsp));
        wr_le32(rsp + 0, PMIC_GLINK_OWNER_USBC);
        wr_le32(rsp + 4, PMIC_GLINK_REQ_RESP);
        wr_le32(rsp + 8, UC_UCSI_READ_BUF_REQ);
        wr_le16(rsp + 12U + UCSI_OFF_VERSION, m->version);
        wr_le32(rsp + 12U + UCSI_OFF_CCI, m->cci);
        memcpy(rsp + 12U + UCSI_OFF_MESSAGE_IN, m->msg_in, sizeof(m->msg_in));
        wr_le32(rsp + 12U + blen, 0U);
        mock_push_rx(m, rsp, 12U + blen + 4U);
        return 0;
    }

    if (owner == PMIC_GLINK_OWNER_USBC && opcode == UC_UCSI_WRITE_BUF_REQ) {
        uint64_t ctrl = rd_le64(buf + 12U + UCSI_OFF_CONTROL);
        uint8_t cmd_id = (uint8_t)(ctrl & 0xFFU);
        if (m->cmd_count < 32) m->cmds[m->cmd_count++] = ctrl;

        /* Strictly enforce mainline UCSI rule: no new command while ACK_COMPLETE was not awaited */
        if (m->awaiting_ack && cmd_id != UCSI_CMD_ACK_CC_CI && cmd_id != UCSI_CMD_PPM_RESET) {
            m->strict_ack_violation = 1;
            m->cci = UCSI_CCI_ERROR | UCSI_CCI_COMMAND_COMPLETE;
        } else if (cmd_id == UCSI_CMD_SET_NTFY_ENABLE && ctrl == UCSI_CMD_SET_NTFY_ENABLE &&
                   (m->cci & UCSI_CCI_RESET_COMPLETE)) {
            /* Clearing pre-set RESET_COMPLETE before PPM_RESET */
            m->cci = UCSI_CCI_COMMAND_COMPLETE;
        } else if (cmd_id == UCSI_CMD_PPM_RESET) {
            m->reset_count++;
            m->awaiting_ack = 0;
            m->cci = UCSI_CCI_RESET_COMPLETE;
        } else if (cmd_id == UCSI_CMD_ACK_CC_CI) {
            m->ack_count++;
            m->awaiting_ack = 0;
            m->cci = UCSI_CCI_ACK_COMPLETE;
        } else if (cmd_id == UCSI_CMD_SET_NTFY_ENABLE) {
            m->awaiting_ack = 1;
            m->cci = UCSI_CCI_COMMAND_COMPLETE;
        } else if (cmd_id == UCSI_CMD_GET_CAPABILITY) {
            m->awaiting_ack = 1;
            memset(m->msg_in, 0, sizeof(m->msg_in));
            wr_le32(m->msg_in + 0, 0x00004146U); /* attributes */
            m->msg_in[4] = 1U;                    /* num_connectors = 1 */
            wr_le16(m->msg_in + 5, (uint16_t)(UCSI_CAP_PDO_DETAILS | UCSI_CAP_ALT_MODE_DETAILS));
            m->cci = UCSI_CCI_COMMAND_COMPLETE | (16U << 8);
        } else if (cmd_id == UCSI_CMD_GET_CONNECTOR_CAP) {
            m->awaiting_ack = 1;
            memset(m->msg_in, 0, sizeof(m->msg_in));
            wr_le32(m->msg_in + 0, 0x000000FFU);
            m->cci = UCSI_CCI_COMMAND_COMPLETE | (4U << 8);
        } else if (cmd_id == UCSI_CMD_GET_CONNECTOR_STATUS) {
            m->awaiting_ack = 1;
            memset(m->msg_in, 0, sizeof(m->msg_in));
            wr_le32(m->msg_in + 0, 0x0000C123U);
            m->cci = UCSI_CCI_COMMAND_COMPLETE | (9U << 8);
        } else {
            m->cci = UCSI_CCI_ERROR | UCSI_CCI_COMMAND_COMPLETE;
        }

        uint8_t rsp[16];
        memset(rsp, 0, sizeof(rsp));
        wr_le32(rsp + 0, PMIC_GLINK_OWNER_USBC);
        wr_le32(rsp + 4, PMIC_GLINK_REQ_RESP);
        wr_le32(rsp + 8, UC_UCSI_WRITE_BUF_REQ);
        wr_le32(rsp + 12, 0U);
        mock_push_rx(m, rsp, sizeof(rsp));
        return 0;
    }

    return -1;
}

static int mock_recv(void *ctx, uint8_t *buf, uint32_t cap, uint32_t timeout_ms) {
    MockPpm *m = (MockPpm *)ctx;
    (void)timeout_ms;
    if (m->rx_head == m->rx_tail) return 0;
    uint32_t n = m->rx_len[m->rx_head];
    if (n > cap) n = cap;
    memcpy(buf, m->rx_q[m->rx_head], n);
    m->rx_head = (m->rx_head + 1) % 8;
    return (int)n;
}

static void mock_sleep(void *ctx, uint32_t ms) {
    ((MockPpm *)ctx)->now_ms += ms;
}

static uint64_t mock_now(void *ctx) {
    return ((MockPpm *)ctx)->now_ms;
}

static void test_ucsi_mainline_init_and_ack(void) {
    MockPpm m;
    memset(&m, 0, sizeof(m));
    m.version = 0x0200U;
    /* Start with stale UCSI_CCI_RESET_COMPLETE already set to verify mainline clear-first sequence */
    m.cci = UCSI_CCI_RESET_COMPLETE;

    BM_IO_OPS ops;
    memset(&ops, 0, sizeof(ops));
    ops.ctx = &m;
    ops.send_pkt = mock_send;
    ops.recv_pkt = mock_recv;
    ops.sleep_ms = mock_sleep;
    ops.now_ms   = mock_now;

    BM_CLIENT cli;
    bm_client_init(&cli, &ops);

    assert(bm_usbc_init(&cli) == 0);
    assert(m.strict_ack_violation == 0);
    assert(m.pan_en_count == 1);
    assert(m.reset_count == 1);
    assert(cli.ucsi_ready == 1);
    assert(cli.ucsi_version == 0x0200U);
    assert(cli.ucsi_num_connectors == 1U);
    assert(cli.ucsi_features == (UCSI_CAP_PDO_DETAILS | UCSI_CAP_ALT_MODE_DETAILS));
    assert(cli.ucsi_last_conn_cap == 0x000000FFU);
    assert(cli.ucsi_last_conn_stat == 0x0000C123U);
    /* Expect exact mainline command sequence:
     * 0: SET_NTFY_ENABLE(0) [clear stale RESET_COMPLETE]
     * 1: PPM_RESET
     * 2: SET_NTFY_ENABLE(CMD_COMPLETE | ERROR)
     * 3: ACK(CC)
     * 4: GET_CAPABILITY
     * 5: ACK(CC)
     * 6: GET_CONNECTOR_CAP(1)
     * 7: ACK(CC)
     * 8: GET_CONNECTOR_STATUS(1)
     * 9: ACK(CC|CI)
     * 10: SET_NTFY_ENABLE(supported)
     * 11: ACK(CC) */
    assert(m.cmd_count == 12);
    assert(m.cmds[0] == UCSI_CMD_SET_NTFY_ENABLE);
    assert(m.cmds[1] == UCSI_CMD_PPM_RESET);
    assert(m.cmds[2] == (UCSI_CMD_SET_NTFY_ENABLE | UCSI_NTFY_CMD_COMPLETE | UCSI_NTFY_ERROR));
    assert(m.cmds[3] == (UCSI_CMD_ACK_CC_CI | UCSI_ACK_COMMAND_COMPLETE));
    assert(m.cmds[4] == UCSI_CMD_GET_CAPABILITY);
    assert(m.cmds[5] == (UCSI_CMD_ACK_CC_CI | UCSI_ACK_COMMAND_COMPLETE));
    assert(m.cmds[6] == (UCSI_CMD_GET_CONNECTOR_CAP | (1ULL << 16)));
    assert(m.cmds[7] == (UCSI_CMD_ACK_CC_CI | UCSI_ACK_COMMAND_COMPLETE));
    assert(m.cmds[8] == (UCSI_CMD_GET_CONNECTOR_STATUS | (1ULL << 16)));
    assert(m.cmds[9] == (UCSI_CMD_ACK_CC_CI | UCSI_ACK_COMMAND_COMPLETE | UCSI_ACK_CONNECTOR_CHANGE));
    assert(m.cmds[10] == (UCSI_CMD_SET_NTFY_ENABLE | bm_ucsi_supported_ntfy(0x0200U, cli.ucsi_features)));
    assert(m.cmds[11] == (UCSI_CMD_ACK_CC_CI | UCSI_ACK_COMMAND_COMPLETE));
    assert(m.ack_count == 5);
    assert(m.awaiting_ack == 0);

    /* Verify supported_ntfy masks unsupported bits accurately */
    uint64_t n12 = bm_ucsi_supported_ntfy(0x0120U, 0U);
    assert((n12 & UCSI_NTFY_CAM_CHANGE) == 0ULL);
    assert((n12 & UCSI_NTFY_PWR_LEVEL_CHANGE) == 0ULL);
    assert((n12 & UCSI_NTFY_SINK_PATH_STS_CHANGE) == 0ULL);
    uint64_t n20 = bm_ucsi_supported_ntfy(0x0200U, UCSI_CAP_PDO_DETAILS | UCSI_CAP_GET_ATTENTION_VDO);
    assert((n20 & UCSI_NTFY_SINK_PATH_STS_CHANGE) != 0ULL);
    assert((n20 & UCSI_NTFY_ATTENTION) != 0ULL);
    assert((n20 & UCSI_NTFY_PWR_LEVEL_CHANGE) != 0ULL);
    assert((n20 & UCSI_NTFY_CAM_CHANGE) == 0ULL);

    /* Simulate async connector 1 change notification -> verify service acks cleanly */
    m.cci = (1U << 1);
    cli.ucsi_notify_pending = 1;
    bm_service_usbc_pending(&cli);
    assert(m.strict_ack_violation == 0);
    assert(m.ack_count == 6);
    assert(m.awaiting_ack == 0);
}

static void test_dual_fg_and_vdm_crypto(void) {
    assert(bm_compute_dual_fg_percent(66000, 4627000, 72000, 4674000, 0, 1) == 1U);
    assert(bm_compute_dual_fg_percent(4627000, 4627000, 4674000, 4674000, 0, 1) == 100U);

    uint8_t be[16] = { 0,1,2,3, 4,5,6,7, 8,9,10,11, 12,13,14,15 };
    uint8_t wire[16], rt[16];
    bm_vdm_pack_be16_to_wire(be, wire);
    assert(wire[0] == 3 && wire[3] == 0);
    bm_vdm_unpack_wire_to_be16(wire, rt);
    assert(memcmp(be, rt, 16) == 0);

    uint8_t dig[32];
    bm_hmac_sha256((const uint8_t *)"key", 3, (const uint8_t *)"The quick brown fox jumps over the lazy dog", 43, dig);
    const uint8_t exp[32] = {
        0xf7,0xbc,0x83,0xf4,0x30,0x53,0x84,0x24,0xb1,0x32,0x98,0xe6,0xaa,0x6f,0xb1,0x43,
        0xef,0x4d,0x59,0xa1,0x49,0x46,0x17,0x59,0x97,0x47,0x9d,0xbc,0x2d,0x1a,0x3c,0xd8
    };
    assert(memcmp(dig, exp, 32) == 0);
}

int main(void) {
    test_ucsi_mainline_init_and_ack();
    test_dual_fg_and_vdm_crypto();
    printf("PASS: test_battmgr_ucsi_host\n");
    return 0;
}
