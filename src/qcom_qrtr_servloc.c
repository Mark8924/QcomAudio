/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * qcom_qrtr_servloc.c - Lightweight QRTR v1 + QMI Service Locator (0x40 / pd-mapper)
 * for Xiaomi Pad 6S Pro (sheng, SM8550 ADSP).
 */
#include "qcom_qrtr_servloc.h"
#include <stdio.h>
#include <string.h>

#if defined(_MSC_VER) || defined(_WIN32)
#define qr_snprintf _snprintf
#else
#define qr_snprintf snprintf
#endif

#define QAUD_QRTR_CTRL_BYTES 20U
#define QAUD_QRTR_MAX_PKT    1200U

typedef struct _QAUD_PD_DOMAIN {
    const char *domain;
    uint32_t    instance;
    const char *const *services;
} QAUD_PD_DOMAIN;

static const char *const kPdAudio[]  = { "avs/audio", "tms/servreg", NULL };
static const char *const kPdRoot[]   = { "tms/servreg", "kernel/elf_loader", "diag/diag", NULL };
static const char *const kPdChg[]    = { "tms/servreg", "charger/charger", NULL };
static const char *const kPdSensor[] = { "tms/servreg", "sns/sensors", "qsh/sensors", "sensors/registry", NULL };
static const char *const kPdGps[]    = { "gps/gps_service", NULL };

static const QAUD_PD_DOMAIN kShengPdDomains[] = {
    { "msm/adsp/audio_pd",   74U,  kPdAudio  },
    { "msm/adsp/root_pd",    74U,  kPdRoot   },
    { "msm/adsp/charger_pd", 74U,  kPdChg    },
    { "msm/adsp/sensor_pd",  74U,  kPdSensor },
    { "msm/cdsp/root_pd",    76U,  NULL      },
    { "msm/modem/root_pd",   180U, kPdGps    },
};

static uint16_t qr_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t qr_le32(const uint8_t *p) {
    return (uint32_t)qr_le16(p) | ((uint32_t)qr_le16(p + 2) << 16);
}
static void qr_put16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}
static void qr_put32(uint8_t *p, uint32_t v) {
    qr_put16(p, v);
    qr_put16(p + 2, v >> 16);
}

static int qr_emit(QAUD_QRTR *q, uint32_t type, uint32_t from_port,
                   uint32_t node, uint32_t port, const uint8_t *data, uint32_t length) {
    uint8_t pkt[QAUD_QRTR_MAX_PKT];
    uint32_t padded = (length + 3U) & ~3U;
    if (!q || !q->send_fn || QAUD_QRTR_HEADER + padded > sizeof(pkt)) return -1;
    qr_put32(pkt + 0,  1U);
    qr_put32(pkt + 4,  type);
    qr_put32(pkt + 8,  q->local_node);
    qr_put32(pkt + 12, from_port);
    qr_put32(pkt + 16, 0U);
    qr_put32(pkt + 20, length);
    qr_put32(pkt + 24, node);
    qr_put32(pkt + 28, port);
    if (length > 0U && data) memcpy(pkt + QAUD_QRTR_HEADER, data, length);
    if (padded > length) memset(pkt + QAUD_QRTR_HEADER + length, 0, padded - length);
    if (q->send_fn(q->ctx, pkt, QAUD_QRTR_HEADER + padded) != 0) return -1;
    q->tx_packets++;
    return 0;
}

static int qr_control(QAUD_QRTR *q, uint32_t command, const uint32_t words[4]) {
    uint8_t body[QAUD_QRTR_CTRL_BYTES];
    memset(body, 0, sizeof(body));
    qr_put32(body, command);
    if (words) {
        for (uint32_t i = 0; i < 4U; i++) qr_put32(body + 4U + i * 4U, words[i]);
    }
    return qr_emit(q, command, QAUD_QRTR_PORT_CTRL, q->remote_node, QAUD_QRTR_PORT_CTRL, body, sizeof(body));
}

static void qr_announce(QAUD_QRTR *q, uint32_t idx) {
    uint32_t words[4];
    uint8_t body[QAUD_QRTR_CTRL_BYTES];
    if (idx >= q->local_count || q->local[idx].service == 0U) return;
    words[0] = q->local[idx].service;
    words[1] = q->local[idx].instance;
    words[2] = q->local_node;
    words[3] = q->local[idx].port;
    (void)qr_control(q, QAUD_QRTR_NEW_SERVER, words);
    if (q->remote_node != QAUD_QRTR_NODE_BROADCAST) {
        memset(body, 0, sizeof(body));
        qr_put32(body, QAUD_QRTR_NEW_SERVER);
        for (uint32_t k = 0; k < 4U; k++) qr_put32(body + 4U + k * 4U, words[k]);
        (void)qr_emit(q, QAUD_QRTR_NEW_SERVER, QAUD_QRTR_PORT_CTRL,
                      QAUD_QRTR_NODE_BROADCAST, QAUD_QRTR_PORT_CTRL, body, sizeof(body));
    }
}

static int qr_same(const char *a, const uint8_t *b, uint32_t n) {
    uint32_t i = 0U;
    for (; i < n && a[i]; i++) {
        if ((uint8_t)a[i] != b[i]) return 0;
    }
    return (i == n && a[i] == 0) ? 1 : 0;
}

static int qr_provides(const QAUD_PD_DOMAIN *d, const uint8_t *name, uint32_t n) {
    if (qr_same("tms/servreg", name, n)) return 1;
    if (d->services) {
        for (uint32_t i = 0; d->services[i]; i++) {
            if (qr_same(d->services[i], name, n)) return 1;
        }
    }
    return 0;
}

static const uint8_t *qr_qmi_tlv(const uint8_t *tlvs, uint32_t tlen, uint8_t type, uint32_t *out_sz) {
    uint32_t at = 0U;
    while (at + 3U <= tlen) {
        uint32_t n = qr_le16(tlvs + at + 1U);
        if (n > tlen - at - 3U) return NULL;
        if (tlvs[at] == type) {
            if (out_sz) *out_sz = n;
            return tlvs + at + 3U;
        }
        at += 3U + n;
    }
    return NULL;
}

static uint32_t qr_servloc_build_ans(const uint8_t *req, uint32_t req_len,
                                     uint8_t *out, uint32_t cap,
                                     char *out_name, uint32_t out_name_cap) {
    if (out_name && out_name_cap > 0U) out_name[0] = 0;
    if (req_len < QAUD_QMI_HEADER) return 0U;
    uint8_t  qtype = req[0];
    uint16_t txn   = qr_le16(req + 1);
    uint16_t msgid = qr_le16(req + 3);
    uint16_t qlen  = qr_le16(req + 5);
    if (qtype != QAUD_QMI_REQUEST || msgid != QAUD_SERVLOC_GET_DOMAINS) return 0U;
    if ((uint32_t)qlen > req_len - QAUD_QMI_HEADER) return 0U;

    const uint8_t *tlvs = req + QAUD_QMI_HEADER;
    uint32_t name_sz = 0U, skip_sz = 0U;
    const uint8_t *name = qr_qmi_tlv(tlvs, qlen, 0x01U, &name_sz);
    const uint8_t *skip = qr_qmi_tlv(tlvs, qlen, 0x10U, &skip_sz);
    if (!name || name_sz > 64U || (skip && skip_sz != 4U)) return 0U;
    while (name_sz > 0U && name[name_sz - 1U] == 0U) name_sz--;
    if (out_name && out_name_cap > 1U) {
        uint32_t cp = (name_sz < out_name_cap - 1U) ? name_sz : (out_name_cap - 1U);
        for (uint32_t i = 0; i < cp; i++) {
            out_name[i] = (name[i] >= 0x20U && name[i] <= 0x7EU) ? (char)name[i] : '.';
        }
        out_name[cp] = 0;
    }

    uint32_t first = skip ? qr_le32(skip) : 0U;
    if (cap < QAUD_QMI_HEADER + 7U + 5U + 5U + 4U) return 0U;

    uint8_t *p = out + QAUD_QMI_HEADER;
    p[0] = 0x02U; qr_put16(p + 1, 4U); qr_put32(p + 3, 0U); p += 7U;

    uint32_t total = 0U, listed = 0U;
    uint8_t *list_tlv = p + 10U;
    uint8_t *entry = list_tlv + 4U;
    uint32_t dcnt = (uint32_t)(sizeof(kShengPdDomains) / sizeof(kShengPdDomains[0]));
    for (uint32_t i = 0; i < dcnt; i++) {
        if (!qr_provides(&kShengPdDomains[i], name, name_sz)) continue;
        uint32_t idx = total++;
        if (idx < first || listed >= 32U) continue;
        uint32_t n = (uint32_t)strlen(kShengPdDomains[i].domain);
        if (n > 64U) n = 64U;
        if ((uint32_t)(entry - out) + 1U + n + 9U > cap) return 0U;
        entry[0] = (uint8_t)n;
        memcpy(entry + 1, kShengPdDomains[i].domain, n);
        entry += 1U + n;
        qr_put32(entry, kShengPdDomains[i].instance);
        entry[4] = 0U;
        qr_put32(entry + 5, 0U);
        entry += 9U;
        listed++;
    }

    p[0] = 0x10U; qr_put16(p + 1, 2U); qr_put16(p + 3, total); p += 5U;
    p[0] = 0x11U; qr_put16(p + 1, 2U); qr_put16(p + 3, 1U);    p += 5U;
    if (listed > 0U) {
        p[0] = 0x12U;
        qr_put16(p + 1, (uint32_t)(entry - p - 3));
        p[3] = (uint8_t)listed;
        p = entry;
    }

    out[0] = QAUD_QMI_RESPONSE;
    qr_put16(out + 1, txn);
    qr_put16(out + 3, msgid);
    qr_put16(out + 5, (uint32_t)(p - out - QAUD_QMI_HEADER));
    return (uint32_t)(p - out);
}

void qaud_qrtr_init(QAUD_QRTR *q, QAUD_QRTR_SEND_FN send_fn, QAUD_QRTR_LOG_FN log_fn, void *ctx) {
    if (!q) return;
    memset(q, 0, sizeof(*q));
    q->local_node  = 1U;
    q->remote_node = QAUD_QRTR_NODE_BROADCAST;
    q->send_fn     = send_fn;
    q->log_fn      = log_fn;
    q->ctx         = ctx;
    q->local[0].service  = QAUD_SERVLOC_SERVICE;
    q->local[0].instance = QAUD_SERVLOC_INSTANCE;
    q->local[0].port     = QAUD_SERVLOC_PORT;
    q->local_count       = 1U;
}

int qaud_qrtr_add_local(QAUD_QRTR *q, uint32_t service, uint32_t instance, uint32_t port) {
    if (!q || q->local_count >= QAUD_QRTR_MAX_LOCAL) return -1;
    uint32_t idx = q->local_count++;
    q->local[idx].service  = service;
    q->local[idx].instance = instance;
    q->local[idx].port     = port;
    if (q->hello_received && service != 0U) {
        qr_announce(q, idx);
    }
    return 0;
}

int qaud_qrtr_send_data(QAUD_QRTR *q, uint32_t from_port, uint32_t dst_node, uint32_t dst_port,
                        const uint8_t *data, uint32_t length) {
    return qr_emit(q, QAUD_QRTR_DATA, from_port, dst_node, dst_port, data, length);
}

void qaud_qrtr_start(QAUD_QRTR *q) {
    if (!q || q->hello_sent) return;
    if (qr_control(q, QAUD_QRTR_HELLO, NULL) == 0) {
        q->hello_sent = 1U;
    }
}

int qaud_qrtr_receive(QAUD_QRTR *q, const uint8_t *packet, uint32_t length) {
    if (!q || !packet || length < QAUD_QRTR_HEADER || qr_le32(packet) != 1U) return -1;
    uint32_t type     = qr_le32(packet + 4);
    uint32_t src_node = qr_le32(packet + 8);
    uint32_t src_port = qr_le32(packet + 12);
    uint32_t confirm  = qr_le32(packet + 16);
    uint32_t size     = qr_le32(packet + 20);
    uint32_t dst_node = qr_le32(packet + 24);
    uint32_t dst_port = qr_le32(packet + 28);
    if (size > length - QAUD_QRTR_HEADER) return -1;

    const uint8_t *data = packet + QAUD_QRTR_HEADER;
    q->rx_packets++;

    if (type == QAUD_QRTR_DATA) {
        if (dst_port == QAUD_SERVLOC_PORT) {
            uint8_t ans[448];
            char sname[68];
            q->servloc_reqs++;
            uint32_t alen = qr_servloc_build_ans(data, size, ans, sizeof(ans), sname, sizeof(sname));
            if (alen > 0U && qr_emit(q, QAUD_QRTR_DATA, dst_port, src_node, src_port, ans, alen) == 0) {
                q->servloc_ans++;
                if (q->log_fn && q->servloc_ans <= 12U) {
                    char msg[128];
                    qr_snprintf(msg, sizeof(msg) - 1U, "[QRTR] SERVLOC #%u '%s' -> %uB\r\n",
                                (unsigned)q->servloc_ans, sname, (unsigned)alen);
                    msg[sizeof(msg) - 1U] = 0;
                    q->log_fn(q->ctx, msg);
                }
            }
        } else if (q->data_fn) {
            q->data_fn(q->ctx, dst_port, src_node, src_port, data, size);
        }
        if (confirm != 0U) {
            uint32_t words[4];
            words[0] = dst_node; words[1] = dst_port; words[2] = 0U; words[3] = 0U;
            (void)qr_control(q, QAUD_QRTR_RESUME_TX, words);
        }
        return 0;
    }

    if (size < 4U) return -1;
    switch (type) {
    case QAUD_QRTR_HELLO:
        q->remote_node = src_node;
        if (!q->hello_sent) qaud_qrtr_start(q);
        q->hello_received = 1U;
        for (uint32_t i = 0; i < q->local_count; i++) qr_announce(q, i);
        break;
    case QAUD_QRTR_NEW_LOOKUP:
        if (size >= QAUD_QRTR_CTRL_BYTES) {
            uint32_t svc = qr_le32(data + 4);
            for (uint32_t i = 0; i < q->local_count; i++) {
                if (q->local[i].service == svc) qr_announce(q, i);
            }
        }
        break;
    case QAUD_QRTR_NEW_SERVER:
        if (size >= QAUD_QRTR_CTRL_BYTES && q->remote_count < QAUD_QRTR_MAX_REMOTE) {
            uint32_t svc = qr_le32(data + 4);
            uint32_t ins = qr_le32(data + 8);
            uint32_t nd  = qr_le32(data + 12);
            uint32_t pt  = qr_le32(data + 16);
            if (svc || ins || nd || pt) {
                q->remote[q->remote_count].service  = svc;
                q->remote[q->remote_count].instance = ins;
                q->remote[q->remote_count].node     = nd;
                q->remote[q->remote_count].port     = pt;
                q->remote_count++;
                if (q->log_fn && q->remote_count <= 24U) {
                    char msg[112];
                    qr_snprintf(msg, sizeof(msg) - 1U, "[QRTR] REMOTE #%u svc=%u ins=0x%x node=%u port=%u\r\n",
                                (unsigned)q->remote_count, (unsigned)svc, (unsigned)ins, (unsigned)nd, (unsigned)pt);
                    msg[sizeof(msg) - 1U] = 0;
                    q->log_fn(q->ctx, msg);
                }
                if (q->new_svc_fn) {
                    q->new_svc_fn(q->ctx, svc, ins, nd, pt);
                }
            }
        }
        break;
    case QAUD_QRTR_BYE:
        q->remote_count   = 0U;
        q->hello_received = 0U;
        break;
    default:
        break;
    }
    return 0;
}
