/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * qcom_qrtr_servloc.h - Lightweight QRTR v1 + QMI Service Locator (0x40 / pd-mapper)
 * for QcomAudio's shared SM8550 ADSP SMEM GLink hub (root_pd, audio_pd, charger_pd, sensor_pd).
 * Freestanding C (MSVC /kernel + Clang/GCC compatible, zero stdint.h dependency).
 */
#ifndef QCOM_QRTR_SERVLOC_H
#define QCOM_QRTR_SERVLOC_H

#include "winsheng_battmgr_ipc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QAUD_QRTR_HEADER          32U
#define QAUD_QRTR_PORT_CTRL       0xFFFFFFFEU
#define QAUD_QRTR_NODE_BROADCAST  0xFFFFFFFFU
#define QAUD_QRTR_MAX_LOCAL       16U
#define QAUD_QRTR_MAX_REMOTE      64U

#define QAUD_QRTR_DATA            1U
#define QAUD_QRTR_HELLO           2U
#define QAUD_QRTR_BYE             3U
#define QAUD_QRTR_NEW_SERVER      4U
#define QAUD_QRTR_DEL_SERVER      5U
#define QAUD_QRTR_DEL_CLIENT      6U
#define QAUD_QRTR_RESUME_TX       7U
#define QAUD_QRTR_NEW_LOOKUP      10U

#define QAUD_QMI_HEADER           7U
#define QAUD_QMI_REQUEST          0U
#define QAUD_QMI_RESPONSE         2U
#define QAUD_SERVLOC_SERVICE      0x40U
#define QAUD_SERVLOC_INSTANCE     0x101U
#define QAUD_SERVLOC_GET_DOMAINS  0x21U
#define QAUD_SERVLOC_PORT         1U

typedef struct _QAUD_QRTR QAUD_QRTR;
typedef int  (*QAUD_QRTR_SEND_FN)(void *ctx, const uint8_t *pkt, uint32_t len);
typedef void (*QAUD_QRTR_LOG_FN)(void *ctx, const char *line);
typedef void (*QAUD_QRTR_DATA_FN)(void *ctx, uint32_t dst_port, uint32_t src_node,
                                  uint32_t src_port, const uint8_t *data, uint32_t len);
typedef void (*QAUD_QRTR_NEW_SVC_FN)(void *ctx, uint32_t svc, uint32_t ins,
                                     uint32_t node, uint32_t port);

typedef struct _QAUD_QRTR_LOCAL_SVC {
    uint32_t service;
    uint32_t instance;
    uint32_t port;
} QAUD_QRTR_LOCAL_SVC;

typedef struct _QAUD_QRTR_REMOTE_SVC {
    uint32_t service;
    uint32_t instance;
    uint32_t node;
    uint32_t port;
} QAUD_QRTR_REMOTE_SVC;

struct _QAUD_QRTR {
    uint32_t local_node;
    uint32_t remote_node;
    uint8_t  hello_sent;
    uint8_t  hello_received;
    QAUD_QRTR_SEND_FN    send_fn;
    QAUD_QRTR_LOG_FN     log_fn;
    QAUD_QRTR_DATA_FN    data_fn;
    QAUD_QRTR_NEW_SVC_FN new_svc_fn;
    void                *ctx;
    QAUD_QRTR_LOCAL_SVC  local[QAUD_QRTR_MAX_LOCAL];
    uint32_t local_count;
    QAUD_QRTR_REMOTE_SVC remote[QAUD_QRTR_MAX_REMOTE];
    uint32_t remote_count;
    uint32_t rx_packets;
    uint32_t tx_packets;
    uint32_t servloc_reqs;
    uint32_t servloc_ans;
};

void qaud_qrtr_init(QAUD_QRTR *q, QAUD_QRTR_SEND_FN send_fn, QAUD_QRTR_LOG_FN log_fn, void *ctx);
int  qaud_qrtr_add_local(QAUD_QRTR *q, uint32_t service, uint32_t instance, uint32_t port);
int  qaud_qrtr_send_data(QAUD_QRTR *q, uint32_t from_port, uint32_t dst_node, uint32_t dst_port,
                         const uint8_t *data, uint32_t length);
void qaud_qrtr_start(QAUD_QRTR *q);
int  qaud_qrtr_receive(QAUD_QRTR *q, const uint8_t *packet, uint32_t length);

#ifdef __cplusplus
}
#endif

#endif /* QCOM_QRTR_SERVLOC_H */
