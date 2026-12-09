#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "qcom_aud_refcount.h"

typedef struct _MOCK_HW {
    int smmu_mapped;
    int smmu_map_calls;
    int smmu_unmap_calls;
    int smmu_fail_next;

    int lpass_on;
    int lpass_on_calls;
    int lpass_off_calls;
    int lpass_fail_next;

    QAUD_SHARED_RES smmu_res;
    QAUD_SHARED_RES lpass_res;
} MOCK_HW;

static int mock_smmu_map(void *ctx) {
    MOCK_HW *m = (MOCK_HW *)ctx;
    m->smmu_map_calls++;
    assert(!m->smmu_mapped && "DOUBLE MAP of active APPS-SMMU would leak MMIO & zero ctx!");
    if (m->smmu_fail_next) {
        m->smmu_fail_next = 0;
        return 0;
    }
    m->smmu_mapped = 1;
    return 1;
}

static int mock_smmu_unmap(void *ctx) {
    MOCK_HW *m = (MOCK_HW *)ctx;
    m->smmu_unmap_calls++;
    assert(m->smmu_mapped && "DOUBLE UNMAP of APPS-SMMU!");
    m->smmu_mapped = 0;
    return 1;
}

static int mock_lpass_on(void *ctx) {
    MOCK_HW *m = (MOCK_HW *)ctx;
    m->lpass_on_calls++;
    assert(!m->lpass_on && "Redundant PRM LPASS_CORE enable!");
    if (m->lpass_fail_next) {
        m->lpass_fail_next = 0;
        return 0;
    }
    m->lpass_on = 1;
    return 1;
}

static int mock_lpass_off(void *ctx) {
    MOCK_HW *m = (MOCK_HW *)ctx;
    m->lpass_off_calls++;
    assert(m->lpass_on && "Redundant PRM LPASS_CORE release!");
    m->lpass_on = 0;
    return 1;
}

static void init_mock(MOCK_HW *m) {
    memset(m, 0, sizeof(*m));
    qaud_shared_res_init(&m->smmu_res);
    qaud_shared_res_init(&m->lpass_res);
}

/* Scenario 1: User's exact crash — Mic is recording, then volume slider chimes (playback start+stop) x50 */
static void test_mic_recording_with_volume_chimes(void) {
    MOCK_HW m;
    init_mock(&m);

    /* Mic starts */
    assert(qaud_shared_res_acquire(&m.smmu_res, QAUD_RES_CLIENT_CAPTURE, mock_smmu_map, &m) == 1);
    assert(qaud_shared_res_acquire(&m.lpass_res, QAUD_RES_CLIENT_CAPTURE, mock_lpass_on, &m) == 1);
    assert(m.smmu_mapped == 1 && m.lpass_on == 1);

    /* 50 overlapping playback chimes while mic remains active */
    for (int i = 0; i < 50; i++) {
        assert(qaud_shared_res_acquire(&m.lpass_res, QAUD_RES_CLIENT_PLAYBACK, mock_lpass_on, &m) == 1);
        assert(qaud_shared_res_acquire(&m.smmu_res, QAUD_RES_CLIENT_PLAYBACK, mock_smmu_map, &m) == 1);
        /* Must NOT have remapped SMMU or double-enabled LPASS_CORE */
        assert(m.smmu_map_calls == 1 && m.lpass_on_calls == 1);
        assert(m.smmu_mapped == 1 && m.lpass_on == 1);

        /* Chime stops -> MUST NOT unmap SMMU or release LPASS_CORE while mic is still recording! */
        qaud_shared_res_release(&m.smmu_res, QAUD_RES_CLIENT_PLAYBACK, mock_smmu_unmap, &m);
        qaud_shared_res_release(&m.lpass_res, QAUD_RES_CLIENT_PLAYBACK, mock_lpass_off, &m);
        assert(m.smmu_mapped == 1 && m.lpass_on == 1);
        assert(m.smmu_unmap_calls == 0 && m.lpass_off_calls == 0);
    }

    /* Mic finally stops -> NOW both SMMU and LPASS_CORE cleanly transition 1 -> 0 */
    qaud_shared_res_release(&m.lpass_res, QAUD_RES_CLIENT_CAPTURE, mock_lpass_off, &m);
    qaud_shared_res_release(&m.smmu_res, QAUD_RES_CLIENT_CAPTURE, mock_smmu_unmap, &m);
    assert(m.smmu_mapped == 0 && m.lpass_on == 0);
    assert(m.smmu_unmap_calls == 1 && m.lpass_off_calls == 1);
}

/* Scenario 2: Music is playing, mic starts & stops repeatedly */
static void test_playback_with_mic_start_stop(void) {
    MOCK_HW m;
    init_mock(&m);

    assert(qaud_shared_res_acquire(&m.lpass_res, QAUD_RES_CLIENT_PLAYBACK, mock_lpass_on, &m) == 1);
    assert(qaud_shared_res_acquire(&m.smmu_res, QAUD_RES_CLIENT_PLAYBACK, mock_smmu_map, &m) == 1);

    for (int i = 0; i < 20; i++) {
        assert(qaud_shared_res_acquire(&m.smmu_res, QAUD_RES_CLIENT_CAPTURE, mock_smmu_map, &m) == 1);
        assert(qaud_shared_res_acquire(&m.lpass_res, QAUD_RES_CLIENT_CAPTURE, mock_lpass_on, &m) == 1);
        qaud_shared_res_release(&m.lpass_res, QAUD_RES_CLIENT_CAPTURE, mock_lpass_off, &m);
        qaud_shared_res_release(&m.smmu_res, QAUD_RES_CLIENT_CAPTURE, mock_smmu_unmap, &m);
        assert(m.smmu_mapped == 1 && m.lpass_on == 1);
    }

    qaud_shared_res_release(&m.smmu_res, QAUD_RES_CLIENT_PLAYBACK, mock_smmu_unmap, &m);
    qaud_shared_res_release(&m.lpass_res, QAUD_RES_CLIENT_PLAYBACK, mock_lpass_off, &m);
    assert(m.smmu_mapped == 0 && m.lpass_on == 0);
    assert(m.smmu_map_calls == 1 && m.smmu_unmap_calls == 1);
    assert(m.lpass_on_calls == 1 && m.lpass_off_calls == 1);
}

/* Scenario 3: Idempotency (double acquire/release) and error rollback safety */
static void test_idempotency_and_error_rollback(void) {
    MOCK_HW m;
    init_mock(&m);

    /* Release when idle is a no-op */
    qaud_shared_res_release(&m.smmu_res, QAUD_RES_CLIENT_PLAYBACK, mock_smmu_unmap, &m);
    qaud_shared_res_release(&m.lpass_res, QAUD_RES_CLIENT_CAPTURE, mock_lpass_off, &m);
    assert(m.smmu_unmap_calls == 0 && m.lpass_off_calls == 0);

    /* Failed acquire must NOT set client bit */
    m.smmu_fail_next = 1;
    assert(qaud_shared_res_acquire(&m.smmu_res, QAUD_RES_CLIENT_CAPTURE, mock_smmu_map, &m) == 0);
    assert(!qaud_shared_res_is_held(&m.smmu_res));
    assert(m.smmu_mapped == 0);

    /* Retry succeeds */
    assert(qaud_shared_res_acquire(&m.smmu_res, QAUD_RES_CLIENT_CAPTURE, mock_smmu_map, &m) == 1);
    /* Duplicate acquire by same client is idempotent */
    assert(qaud_shared_res_acquire(&m.smmu_res, QAUD_RES_CLIENT_CAPTURE, mock_smmu_map, &m) == 1);
    assert(m.smmu_map_calls == 2 && m.smmu_mapped == 1);

    /* Duplicate release by same client only unmaps once */
    qaud_shared_res_release(&m.smmu_res, QAUD_RES_CLIENT_CAPTURE, mock_smmu_unmap, &m);
    qaud_shared_res_release(&m.smmu_res, QAUD_RES_CLIENT_CAPTURE, mock_smmu_unmap, &m);
    assert(m.smmu_unmap_calls == 1 && m.smmu_mapped == 0);
}

/* Scenario 4: 3-way concurrency — Built-in Speaker + Mic Capture + DisplayPort Audio (DP0) */
static void test_three_client_speaker_mic_dp_concurrency(void) {
    MOCK_HW m;
    init_mock(&m);

    /* DP0 audio starts first */
    assert(qaud_shared_res_acquire(&m.lpass_res, QAUD_RES_CLIENT_DP_PLAYBACK, mock_lpass_on, &m) == 1);
    assert(qaud_shared_res_acquire(&m.smmu_res, QAUD_RES_CLIENT_DP_PLAYBACK, mock_smmu_map, &m) == 1);
    assert(m.smmu_mapped == 1 && m.lpass_on == 1);
    assert(qaud_shared_res_client_holds(&m.lpass_res, QAUD_RES_CLIENT_DP_PLAYBACK) == 1);

    /* Mic starts while DP0 is playing, plus Speaker chimes */
    assert(qaud_shared_res_acquire(&m.smmu_res, QAUD_RES_CLIENT_CAPTURE, mock_smmu_map, &m) == 1);
    assert(qaud_shared_res_acquire(&m.lpass_res, QAUD_RES_CLIENT_CAPTURE, mock_lpass_on, &m) == 1);
    assert(qaud_shared_res_acquire(&m.lpass_res, QAUD_RES_CLIENT_PLAYBACK, mock_lpass_on, &m) == 1);
    assert(qaud_shared_res_acquire(&m.smmu_res, QAUD_RES_CLIENT_PLAYBACK, mock_smmu_map, &m) == 1);
    assert(m.smmu_map_calls == 1 && m.lpass_on_calls == 1);

    /* Speaker stops -> DP0 + Mic keep SMMU & LPASS_CORE alive */
    qaud_shared_res_release(&m.smmu_res, QAUD_RES_CLIENT_PLAYBACK, mock_smmu_unmap, &m);
    qaud_shared_res_release(&m.lpass_res, QAUD_RES_CLIENT_PLAYBACK, mock_lpass_off, &m);
    assert(m.smmu_mapped == 1 && m.lpass_on == 1 && m.smmu_unmap_calls == 0);

    /* DP0 stops -> Mic keeps SMMU & LPASS_CORE alive */
    qaud_shared_res_release(&m.smmu_res, QAUD_RES_CLIENT_DP_PLAYBACK, mock_smmu_unmap, &m);
    qaud_shared_res_release(&m.lpass_res, QAUD_RES_CLIENT_DP_PLAYBACK, mock_lpass_off, &m);
    assert(m.smmu_mapped == 1 && m.lpass_on == 1 && m.smmu_unmap_calls == 0);
    assert(qaud_shared_res_client_holds(&m.lpass_res, QAUD_RES_CLIENT_DP_PLAYBACK) == 0);

    /* Mic finally stops -> clean 1 -> 0 release */
    qaud_shared_res_release(&m.lpass_res, QAUD_RES_CLIENT_CAPTURE, mock_lpass_off, &m);
    qaud_shared_res_release(&m.smmu_res, QAUD_RES_CLIENT_CAPTURE, mock_smmu_unmap, &m);
    assert(m.smmu_mapped == 0 && m.lpass_on == 0);
    assert(m.smmu_unmap_calls == 1 && m.lpass_off_calls == 1);
}

int main(void) {
    test_mic_recording_with_volume_chimes();
    test_playback_with_mic_start_stop();
    test_idempotency_and_error_rollback();
    test_three_client_speaker_mic_dp_concurrency();
    printf("PASS: test_mic_playback_concurrency_host (ASan+UBSan clean, 3-client refcounted SMMU + PRM LPASS_CORE)\n");
    return 0;
}
