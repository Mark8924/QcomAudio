#pragma once
#include <stdint.h>

/*
 * Shared LPASS Audio Resource Reference Counter (Playback + Capture).
 *
 * Both the speaker playback stream (SEC_MI2S -> 6x CS35L43) and the microphone
 * capture stream (WCD9380 -> SWR_TX -> TX_MACRO -> CODEC_DMA_TX_3) share:
 *   1. APPS-SMMU Audio context bank (ADSP SIDs 0x1001/0x1081 + 0x1061).
 *   2. ADSP PRM LPASS_CORE hardware vote (PARAM_ID_RSC_LPASS_CORE, srcPort=7).
 *
 * Without per-client reference counting:
 *   - Starting playback while mic is recording re-calls AppsSmmuMapAudio(),
 *     which zeroed the active APPS_SMMU_AUDIO_CTX and leaked its MMIO mapping.
 *   - Stopping a short chime/playback while mic is recording unmapped APPS-SMMU
 *     SIDs 0x1001/0x1061 and released PRM LPASS_CORE to 0 right out from under
 *     active mic DMA, causing an immediate ADSP SMMU/NoC fault & SoC reboot.
 *   - Stopping mic capture while playback is running released PRM LPASS_CORE
 *     out from under active speaker DMA.
 *
 * Caller MUST hold Hw->CtrlLock across all acquire/release transitions.
 */

#define QAUD_RES_CLIENT_PLAYBACK    (1U << 0)
#define QAUD_RES_CLIENT_CAPTURE     (1U << 1)
#define QAUD_RES_CLIENT_DP_PLAYBACK (1U << 2)

typedef int (*QAUD_RES_OP_FN)(void *ctx);

typedef struct _QAUD_SHARED_RES {
    uint32_t held_mask;
} QAUD_SHARED_RES;

static inline void qaud_shared_res_init(QAUD_SHARED_RES *res) {
    if (res) res->held_mask = 0U;
}

static inline int qaud_shared_res_is_held(const QAUD_SHARED_RES *res) {
    return (res && res->held_mask != 0U) ? 1 : 0;
}

static inline int qaud_shared_res_client_holds(const QAUD_SHARED_RES *res, uint32_t client_bit) {
    return (res && ((res->held_mask & client_bit) != 0U)) ? 1 : 0;
}

/* Idempotent acquire: calls enable_fn ONLY on 0 -> non-zero transition. */
static inline int qaud_shared_res_acquire(QAUD_SHARED_RES *res, uint32_t client_bit,
                                          QAUD_RES_OP_FN enable_fn, void *ctx) {
    if (!res || client_bit == 0U) return 0;
    if ((res->held_mask & client_bit) != 0U) {
        return 1; /* already held by this client */
    }
    if (res->held_mask == 0U) {
        if (enable_fn && !enable_fn(ctx)) {
            return 0;
        }
    }
    res->held_mask |= client_bit;
    return 1;
}

/* Idempotent release: calls disable_fn ONLY on non-zero -> 0 transition. */
static inline void qaud_shared_res_release(QAUD_SHARED_RES *res, uint32_t client_bit,
                                           QAUD_RES_OP_FN disable_fn, void *ctx) {
    if (!res || client_bit == 0U) return;
    if ((res->held_mask & client_bit) == 0U) {
        return; /* not held by this client */
    }
    res->held_mask &= ~client_bit;
    if (res->held_mask == 0U) {
        if (disable_fn) (void)disable_fn(ctx);
    }
}
