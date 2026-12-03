/*
 * qcom_battmgr_mipps.h - Mainline Linux XIAOMI_BATTMGR_SM8550 (qcom_battmgr.c +
 * 0011-xiaomi-battmgr.patch) & Xiaomi MiPPS 120W + Dual Fuel Gauge HMAC-SHA256
 * Authentication Engine for Xiaomi Pad 6S Pro (sheng, SM8550).
 *
 * Portable pure-C module (compiles identically in Windows ARM64 kernel driver
 * and macOS/Linux host unit tests).
 */
#ifndef QCOM_BATTMGR_MIPPS_H
#define QCOM_BATTMGR_MIPPS_H

#include <stddef.h>
#include "winsheng_battmgr_ipc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* PMIC GLink header & opcodes (mainline drivers/power/supply/qcom_battmgr.c +
 * drivers/soc/qcom/pmic_glink_altmode.c + drivers/usb/typec/ucsi/ucsi_glink.c) */
#define PMIC_GLINK_OWNER_BATTMGR        32778U
#define PMIC_GLINK_OWNER_USBC           32779U
#define PMIC_GLINK_OWNER_USBC_PAN       32780U
#define PMIC_GLINK_REQ_RESP             1U
#define PMIC_GLINK_NOTIFY               2U

#define BATTMGR_REQUEST_NOTIFICATION    0x04U
#define BATTMGR_NOTIFICATION            0x07U
#define BATTMGR_BAT_PROPERTY_GET        0x30U
#define BATTMGR_BAT_PROPERTY_SET        0x31U
#define BATTMGR_USB_PROPERTY_GET        0x32U
#define BATTMGR_USB_PROPERTY_SET        0x33U
#define BATTMGR_XM_PROPERTY_GET         0x50U
#define BATTMGR_XM_PROPERTY_SET         0x51U

/* Mainline UCSI over PMIC GLINK (owner = PMIC_GLINK_OWNER_USBC 32779) */
#define UC_UCSI_READ_BUF_REQ            0x11U
#define UC_UCSI_WRITE_BUF_REQ           0x12U
#define UC_UCSI_USBC_NOTIFY_IND         0x13U

#define UCSI_BUF_V1_SIZE                48U
#define UCSI_BUF_V2_SIZE                528U
#define UCSI_OFF_VERSION                0U
#define UCSI_OFF_CCI                    4U
#define UCSI_OFF_CONTROL                8U
#define UCSI_OFF_MESSAGE_IN             16U

/* Mainline UCSI commands, CCI flags, ACK bits & Notification Enable mask (drivers/usb/typec/ucsi/ucsi.h) */
#define UCSI_CMD_PPM_RESET              0x01ULL
#define UCSI_CMD_CANCEL                 0x02ULL
#define UCSI_CMD_ACK_CC_CI              0x04ULL
#define UCSI_CMD_SET_NTFY_ENABLE        0x05ULL
#define UCSI_CMD_GET_CAPABILITY         0x06ULL
#define UCSI_CMD_GET_CONNECTOR_CAP      0x07ULL
#define UCSI_CMD_GET_CONNECTOR_STATUS   0x12ULL
#define UCSI_CMD_GET_ERROR_STATUS       0x13ULL

#define UCSI_CCI_CONNECTOR(c)           (((c) >> 1) & 0x7FU)
#define UCSI_CCI_LENGTH(c)              (((c) >> 8) & 0xFFU)
#define UCSI_CCI_NOT_SUPPORTED          (1U << 25)
#define UCSI_CCI_CANCEL_COMPLETE        (1U << 26)
#define UCSI_CCI_RESET_COMPLETE         (1U << 27)
#define UCSI_CCI_BUSY                   (1U << 28)
#define UCSI_CCI_ACK_COMPLETE           (1U << 29)
#define UCSI_CCI_ERROR                  (1U << 30)
#define UCSI_CCI_COMMAND_COMPLETE       (1U << 31)

#define UCSI_ACK_CONNECTOR_CHANGE       (1ULL << 16)
#define UCSI_ACK_COMMAND_COMPLETE       (1ULL << 17)

#define UCSI_NTFY_CMD_COMPLETE          (1ULL << 16)
#define UCSI_NTFY_EXT_PWR_SRC_CHANGE    (1ULL << 17)
#define UCSI_NTFY_PWR_OPMODE_CHANGE     (1ULL << 18)
#define UCSI_NTFY_ATTENTION             (1ULL << 19)
#define UCSI_NTFY_LPM_FW_UPDATE_REQ     (1ULL << 20)
#define UCSI_NTFY_CAP_CHANGE            (1ULL << 21)
#define UCSI_NTFY_PWR_LEVEL_CHANGE      (1ULL << 22)
#define UCSI_NTFY_PD_RESET_COMPLETE     (1ULL << 23)
#define UCSI_NTFY_CAM_CHANGE            (1ULL << 24)
#define UCSI_NTFY_BAT_STATUS_CHANGE     (1ULL << 25)
#define UCSI_NTFY_SECURITY_REQ_PARTNER  (1ULL << 26)
#define UCSI_NTFY_PARTNER_CHANGE        (1ULL << 27)
#define UCSI_NTFY_PWR_DIR_CHANGE        (1ULL << 28)
#define UCSI_NTFY_SET_RETIMER_MODE      (1ULL << 29)
#define UCSI_NTFY_CONNECTOR_CHANGE      (1ULL << 30)
#define UCSI_NTFY_ERROR                 (1ULL << 31)
#define UCSI_NTFY_SINK_PATH_STS_CHANGE  (1ULL << 32)
#define UCSI_NTFY_ALL_BASE              0xdbe70000ULL

#define UCSI_CAP_ALT_MODE_DETAILS       (1U << 2)
#define UCSI_CAP_PDO_DETAILS            (1U << 4)
#define UCSI_CAP_EXT_SUPPLY_NTFY        (1U << 6)
#define UCSI_CAP_PD_RESET               (1U << 7)
#define UCSI_CAP_GET_ATTENTION_VDO      (1U << 9)
#define UCSI_CAP_FW_UPDATE_REQ          (1U << 10)
#define UCSI_CAP_SECURITY_REQ           (1U << 12)
#define UCSI_CAP_SET_RETIMER_MODE       (1U << 13)

/* Mainline PMIC_LOGS_ADSP_APPS charger_pd ULOG (drivers/soc/qcom/pmic_pdcharger_ulog.c) */
#define PMIC_ULOG_GET_REQ               0x18U
#define PMIC_ULOG_SET_PROP_REQ          0x19U
#define PMIC_ULOG_GET_INIT_REQ          0x23U
#define PMIC_ULOG_MAX_SIZE              8192U

/* Mainline Altmode PAN over PMIC GLINK (owner = PMIC_GLINK_OWNER_USBC_PAN 32780) */
#define USBC_SC8180X_NOTIFY_IND         0x13U
#define USBC_CMD_WRITE_REQ              0x15U
#define USBC_NOTIFY_IND                 0x16U
#define ALTMODE_PAN_EN                  0x10U
#define ALTMODE_PAN_ACK                 0x11U

/* Xiaomi SM8550 (sheng) battery property wire IDs (+1 after BATT_CHG_CTRL_LIM_MAX=11
 * because Xiaomi inserted BATT_CONSTANT_CURRENT at wire ID 12). */
#define XM_WIRE_BATT_STATUS             0U
#define XM_WIRE_BATT_HEALTH             1U
#define XM_WIRE_BATT_PRESENT            2U
#define XM_WIRE_BATT_CHG_TYPE           3U
#define XM_WIRE_BATT_CAPACITY           4U
#define XM_WIRE_BATT_SOH                5U
#define XM_WIRE_BATT_VOLT_OCV           6U
#define XM_WIRE_BATT_VOLT_NOW           7U
#define XM_WIRE_BATT_VOLT_MAX           8U
#define XM_WIRE_BATT_CURR_NOW           9U
#define XM_WIRE_BATT_CHG_CTRL_LIM       10U
#define XM_WIRE_BATT_CHG_CTRL_LIM_MAX   11U
#define XM_WIRE_BATT_CONSTANT_CURRENT   12U
#define XM_WIRE_BATT_TEMP               13U
#define XM_WIRE_BATT_TECHNOLOGY         14U
#define XM_WIRE_BATT_CHG_COUNTER        15U
#define XM_WIRE_BATT_CYCLE_COUNT        16U
#define XM_WIRE_BATT_CHG_FULL_DESIGN    17U
#define XM_WIRE_BATT_CHG_FULL           18U
#define XM_WIRE_BATT_MODEL_NAME         19U
#define XM_WIRE_BATT_TTF_AVG            20U
#define XM_WIRE_BATT_TTE_AVG            21U

/* USB properties (BATTMGR_USB_PROPERTY_GET/SET 0x32/0x33) */
#define BM_USB_ONLINE                   0U
#define BM_USB_VOLT_NOW                 1U
#define BM_USB_VOLT_MAX                 2U
#define BM_USB_CURR_NOW                 3U
#define BM_USB_CURR_MAX                 4U
#define BM_USB_INPUT_CURR_LIMIT         5U
#define BM_USB_TYPE                     6U
#define BM_USB_ADAP_TYPE                7U
#define BM_USB_MOISTURE_DET_EN          8U
#define BM_USB_MOISTURE_DET_STS         9U

/* Xiaomi vendor properties (BATTMGR_XM_PROPERTY_GET/SET 0x50/0x51) */
#define XM_BATT_VERIFY_DIGEST           0x01U
#define XM_BATT_AUTHENTIC               0x03U
#define XM_BATT_REAL_TYPE               0x07U
#define XM_BATT_VERIFY_PROCESS          0x0cU
#define XM_BATT_VDM_CMD_CHARGER_VERSION 0x0dU
#define XM_BATT_VDM_CMD_CHARGER_VOLTAGE 0x0eU
#define XM_BATT_VDM_CMD_CHARGER_TEMP    0x0fU
#define XM_BATT_VDM_CMD_SESSION_SEED    0x10U
#define XM_BATT_VDM_CMD_AUTHENTICATION  0x11U
#define XM_BATT_VDM_CMD_VERIFIED        0x12U
#define XM_BATT_VDM_CMD_REMOVE_COMP     0x13U
#define XM_BATT_VDM_CMD_REVERSE_AUTHEN  0x14U
#define XM_BATT_ADAPTER_ID              0x16U
#define XM_BATT_ADAPTER_SVID            0x17U
#define XM_BATT_PD_VERIFED              0x18U
#define XM_BATT_PDO2                    0x19U
#define XM_BATT_UVDM_STATE              0x1aU
#define XM_BATT_BQ2597X_BUS_CURRENT     0x1dU
#define XM_BATT_BQ2597X_SLAVE_BUS_CURR  0x1eU
#define XM_BATT_BQ2597X_BUS_VOLTAGE     0x20U
#define XM_BATT_INPUT_SUSPEND           0x2aU
#define XM_BATT_FASTCHGMODE             0x2bU
#define XM_BATT_QUICK_CHARGE_TYPE       0x31U
#define XM_BATT_APDO_MAX                0x32U
#define XM_BATT_POWER_MAX               0x33U
#define XM_BATT_FG1_RM                  0x8aU
#define XM_BATT_FG1_FCC                 0x8bU
#define XM_BATT_FG_FAST_CHARGE          0x8fU
#define XM_BATT_SLAVE_AUTHENTIC         0xa5U
#define XM_BATT_FG2_RM                  0xa6U
#define XM_BATT_FG2_FCC                 0xa7U
#define XM_BATT_KEYBOARD_PLUGIN         0xe4U

#define XM_MIPPS_SVID                   0x2717U

/* Pure C SHA-256 & HMAC-SHA256 */
void bm_sha256(const uint8_t *data, size_t len, uint8_t out[32]);
void bm_hmac_sha256(const uint8_t *key, size_t key_len,
                    const uint8_t *msg, size_t msg_len,
                    uint8_t out[32]);

/* Mainline VDM payload packing/unpacking (0011-xiaomi-battmgr.patch exact byte order) */
void bm_vdm_pack_be16_to_wire(const uint8_t be16[16], uint8_t wire16[16]);
void bm_vdm_unpack_wire_to_be16(const uint8_t wire16[16], uint8_t be16[16]);

/* Mainline dual fuel-gauge capacity rounding */
uint32_t bm_compute_dual_fg_percent(uint32_t fg1_rm, uint32_t fg1_fcc,
                                    uint32_t fg2_rm, uint32_t fg2_fcc,
                                    uint32_t fallback_cap_x100, int has_fg);

/* Transport callbacks supplied by QcomAudio (or unit test harness) */
typedef struct _BM_IO_OPS {
    void     *ctx;
    int     (*send_pkt)(void *ctx, const uint8_t *buf, uint32_t len);
    /* Wait up to timeout_ms for one packet; returns >0 bytes received, 0 on timeout, <0 on error/stop */
    int     (*recv_pkt)(void *ctx, uint8_t *buf, uint32_t cap, uint32_t timeout_ms);
    void    (*sleep_ms)(void *ctx, uint32_t ms);
    uint64_t (*now_ms)(void *ctx);
    void    (*rand_bytes)(void *ctx, uint8_t *out, size_t len);
    int     (*is_stopping)(void *ctx);
    void    (*log_line)(void *ctx, const char *line);
} BM_IO_OPS;

typedef struct _BM_CLIENT {
    BM_IO_OPS ops;
    uint32_t  seq;
    uint32_t  notif_count;
    int       notif_pending;
    int       fg_auth_done;
    int       mipps_attempted_for_attach;
    uint32_t  mipps_retries_for_attach;
    uint32_t  last_usb_online;
    uint32_t  last_mipps_rtype;
    uint32_t  last_mipps_svid;
    uint32_t  last_mipps_pdo2;
    /* Mainline UCSI + Altmode PAN state on PMIC_RTR_ADSP_APPS */
    uint16_t  ucsi_version;
    uint16_t  ucsi_features;
    uint8_t   ucsi_num_connectors;
    uint32_t  ucsi_buf_len;
    uint8_t   ucsi_buf[UCSI_BUF_V2_SIZE];
    uint64_t  ucsi_ntfy_mask;
    uint32_t  ucsi_last_cci;
    uint32_t  ucsi_last_conn_stat;
    uint32_t  ucsi_last_conn_cap;
    int       ucsi_ready;
    int       ucsi_notify_pending;
    int       pan_ack_pending;
    uint32_t  pan_ack_port;
    /* Diagnostic charge-pump (BQ2597x / SC8551), USB moisture/LPD & input-suspend telemetry */
    uint32_t  bq_vbus_mv;
    uint32_t  bq_ibus_ma;
    uint32_t  bq_sibus_ma;
    uint32_t  usb_moisture_en;
    uint32_t  usb_moisture_sts;
    uint32_t  input_suspend;
} BM_CLIENT;

uint64_t bm_ucsi_supported_ntfy(uint16_t version, uint16_t features);

void bm_client_init(BM_CLIENT *cli, const BM_IO_OPS *ops);

/* Core serialized PMIC GLINK operations */
int bm_enable_notifications(BM_CLIENT *cli);
int bm_usbc_init(BM_CLIENT *cli);
void bm_handle_async_packet(BM_CLIENT *cli, const uint8_t *pkt, uint32_t len);
void bm_service_usbc_pending(BM_CLIENT *cli);
int bm_req_prop(BM_CLIENT *cli, uint32_t opcode, uint32_t property, uint32_t value, uint32_t *out_val);
int bm_req_xm_vdm(BM_CLIENT *cli, uint32_t opcode, uint32_t property,
                  const uint8_t in_be16[16], uint8_t out_be16[16]);
int bm_req_xm_digest(BM_CLIENT *cli, uint32_t opcode, uint8_t slave,
                     const uint8_t in_digest[32], uint8_t out_digest[32]);

/* Mainline battery + USB + dual fuel gauge poll */
int bm_poll_snapshot(BM_CLIENT *cli, WINSHENG_BATTMGR_SNAPSHOT *snap, int include_slow);

/* Mainline dual fuel gauge HMAC-SHA256 verification (FG1 + FG2) */
int bm_verify_fuel_gauges(BM_CLIENT *cli, int *out_auth0, int *out_auth1);

/* Mainline Xiaomi MiPPS 120W UVDM authentication (matches xiaomi-mipps-auth.py + .nix) */
int bm_run_mipps_auth(BM_CLIENT *cli, int fixed_seed_index, int *out_pd_auth, uint32_t *out_power_max);

/* Mainline Xiaomi keyboard cover attachment notification (XM_BATT_KEYBOARD_PLUGIN 0xe4) */
int bm_set_keyboard_plugin(BM_CLIENT *cli, int attached);

#ifdef __cplusplus
}
#endif

#endif /* QCOM_BATTMGR_MIPPS_H */
