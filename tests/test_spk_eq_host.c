/*
 * Host ASan+UBSan unit test for PixelOS sheng speaker linearization EQ &
 * CS35L43 tweeter/woofer hardware gain balance (src/qcom_spk_eq.h).
 */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/qcom_spk_eq.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static double measure_sine_gain_db(double freq_hz) {
    const double fs = 48000.0;
    const size_t settle = 4800; /* 100 ms settle */
    const size_t meas = 4800;   /* 100 ms measurement window */
    const size_t total = settle + meas;
    const double amp = 16000.0; /* well below soft-clipper knee (28672) */

    int16_t *in = (int16_t *)calloc(total * 2U, sizeof(int16_t));
    int16_t *out = (int16_t *)calloc(total * 2U, sizeof(int16_t));
    assert(in && out);

    for (size_t i = 0; i < total; i++) {
        double v = amp * sin(2.0 * M_PI * freq_hz * (double)i / fs);
        int16_t s = (int16_t)llround(v);
        in[i * 2U + 0U] = s;
        in[i * 2U + 1U] = (int16_t)(-s); /* inverted R to also verify polarity/independence */
    }

    QCOMAUD_SPK_EQ_STATE st;
    qcomaud_spk_eq_reset(&st);
    /* Process in realistic 96-frame (2ms) chunks matching WaveRT pump */
    for (size_t off = 0; off < total; off += 96U) {
        size_t n = (total - off < 96U) ? (total - off) : 96U;
        qcomaud_spk_eq_process_s16_stereo(&st, out + off * 2U, in + off * 2U, n, QCOMAUD_SPK_EQ_MODE_PIXELOS);
    }

    double sum_in = 0.0, sum_out_l = 0.0, sum_out_r = 0.0;
    for (size_t i = settle; i < total; i++) {
        double xi = (double)in[i * 2U];
        double yl = (double)out[i * 2U];
        double yr = (double)out[i * 2U + 1U];
        sum_in += xi * xi;
        sum_out_l += yl * yl;
        sum_out_r += yr * yr;
        assert(abs((int)out[i * 2U] + (int)out[i * 2U + 1U]) <= 1);
    }

    free(in);
    free(out);
    double gain_l = 10.0 * log10(sum_out_l / sum_in);
    double gain_r = 10.0 * log10(sum_out_r / sum_in);
    assert(fabs(gain_l - gain_r) < 0.02);
    return gain_l;
}

static void test_frequency_response(void) {
    struct { double hz; double expect_db; double tol_db; } pts[] = {
        {    47.0,  -8.86, 0.25 },
        {   141.0,  -0.39, 0.20 },
        {   234.0,  -0.83, 0.20 },
        {   469.0,  -6.50, 0.20 },
        {   656.0,  -5.75, 0.20 },
        {  1688.0,  -2.02, 0.20 },
        {  4688.0,  -4.96, 0.20 },
        {  7125.0,  -7.30, 0.20 },
        {  9000.0, -10.74, 0.25 },
        { 11250.0,  -9.49, 0.25 },
        { 13875.0,  -8.18, 0.25 },
    };
    for (size_t i = 0; i < sizeof(pts) / sizeof(pts[0]); i++) {
        double got = measure_sine_gain_db(pts[i].hz);
        printf("  %7.1f Hz: got %+6.2f dB (expect %+6.2f +/- %.2f dB)\n",
               pts[i].hz, got, pts[i].expect_db, pts[i].tol_db);
        assert(fabs(got - pts[i].expect_db) <= pts[i].tol_db);
        /* Peak gain across entire audio band must remain <= 0.0 dB */
        assert(got <= 0.05);
    }
}

static void test_tweeter_gain_mapping(void) {
    /* Bus 0 (SeTop): 0x40=TRL(woofer), 0x41=TLH(tweeter), 0x42=TLL(woofer) */
    assert(qcomaud_cs35l43_is_tweeter(0, 0x40U) == 0);
    assert(qcomaud_cs35l43_is_tweeter(0, 0x41U) == 1);
    assert(qcomaud_cs35l43_is_tweeter(0, 0x42U) == 0);
    /* Bus 1 (Se6): 0x40=BLH(tweeter), 0x41=BLL(woofer), 0x42=BRL(woofer) */
    assert(qcomaud_cs35l43_is_tweeter(1, 0x40U) == 1);
    assert(qcomaud_cs35l43_is_tweeter(1, 0x41U) == 0);
    assert(qcomaud_cs35l43_is_tweeter(1, 0x42U) == 0);

    const uint32_t w_reg = (1U << 10) | (18U << 5);
    const uint32_t t_reg = (1U << 10) | (12U << 5); /* -6 dB */
    assert(qcomaud_cs35l43_amp_gain_reg(0, 0x40U, 1U, 6U) == w_reg);
    assert(qcomaud_cs35l43_amp_gain_reg(0, 0x41U, 1U, 6U) == t_reg);
    assert(qcomaud_cs35l43_amp_gain_reg(0, 0x42U, 1U, 6U) == w_reg);
    assert(qcomaud_cs35l43_amp_gain_reg(1, 0x40U, 1U, 6U) == t_reg);
    assert(qcomaud_cs35l43_amp_gain_reg(1, 0x41U, 1U, 6U) == w_reg);
    assert(qcomaud_cs35l43_amp_gain_reg(1, 0x42U, 1U, 6U) == w_reg);

    /* Bypass mode restores uniform +18.5 dB on all 6 amps */
    assert(qcomaud_cs35l43_amp_gain_reg(0, 0x41U, 0U, 6U) == w_reg);
    assert(qcomaud_cs35l43_amp_gain_reg(1, 0x40U, 0U, 6U) == w_reg);
    /* Trim clamp >= 18 never underflows */
    assert(qcomaud_cs35l43_amp_gain_reg(0, 0x41U, 1U, 99U) == (1U << 10));
}

static void test_extremes_silence_and_bypass(void) {
    QCOMAUD_SPK_EQ_STATE st;
    qcomaud_spk_eq_reset(&st);

    /* 1. Bypass is bit-exact */
    int16_t src[192], dst[192];
    for (int i = 0; i < 192; i++) src[i] = (int16_t)((i * 331) - 32768);
    qcomaud_spk_eq_process_s16_stereo(&st, dst, src, 96U, QCOMAUD_SPK_EQ_MODE_BYPASS);
    assert(memcmp(src, dst, sizeof(src)) == 0);

    /* 2. Full-scale square wave & alternating impulses never wrap/UB */
    for (int i = 0; i < 96; i++) {
        src[i * 2] = (i & 1) ? 32767 : -32768;
        src[i * 2 + 1] = (i < 48) ? 32767 : -32768;
    }
    for (int iter = 0; iter < 50; iter++) {
        qcomaud_spk_eq_process_s16_stereo(&st, dst, src, 96U, QCOMAUD_SPK_EQ_MODE_PIXELOS);
    }

    /* 3. Silence settles cleanly to 0 LSB (no limit-cycle hum/buzz) */
    memset(src, 0, sizeof(src));
    for (int iter = 0; iter < 400; iter++) {
        qcomaud_spk_eq_process_s16_stereo(&st, dst, src, 96U, QCOMAUD_SPK_EQ_MODE_PIXELOS);
    }
    for (int i = 0; i < 192; i++) {
        assert(abs((int)dst[i]) <= 1);
    }

    /* 4. Stereo channel isolation: L impulse must not bleed into R */
    qcomaud_spk_eq_reset(&st);
    memset(src, 0, sizeof(src));
    src[0] = 20000;
    qcomaud_spk_eq_process_s16_stereo(&st, dst, src, 96U, QCOMAUD_SPK_EQ_MODE_PIXELOS);
    for (int i = 0; i < 96; i++) {
        assert(dst[i * 2 + 1] == 0);
    }

    /* 5. Soft-clipper monotonicity & bounds */
    assert(qcomaud_spk_eq_softclip(0) == 0);
    assert(qcomaud_spk_eq_softclip(28672) == 28672);
    assert(qcomaud_spk_eq_softclip(-28672) == -28672);
    assert(qcomaud_spk_eq_softclip(100000) <= 32767 && qcomaud_spk_eq_softclip(100000) > 31000);
    assert(qcomaud_spk_eq_softclip(-100000) >= -32767 && qcomaud_spk_eq_softclip(-100000) < -31000);
}

static void test_abi_and_validator(void) {
    assert(sizeof(QCOMAUD_BIQUAD_Q27) == 20U);
    assert(sizeof(QCOMAUD_EQ_BAND_META) == 8U);
    assert(sizeof(QCOMAUD_SPK_EQ_BLOB) == 312U);

    QCOMAUD_SPK_EQ_BLOB b;
    qcomaud_spk_eq_init_pixelos_default(&b);
    assert(qcomaud_spk_eq_validate_blob(&b) == 1);

    /* Bad magic / version / stage count / tweeter trim / pre-gain */
    QCOMAUD_SPK_EQ_BLOB bad = b; bad.magic = 0x12345678U;
    assert(qcomaud_spk_eq_validate_blob(&bad) == 0);
    bad = b; bad.version = 2U;
    assert(qcomaud_spk_eq_validate_blob(&bad) == 0);
    bad = b; bad.num_stages = 11U;
    assert(qcomaud_spk_eq_validate_blob(&bad) == 0);
    bad = b; bad.tweeter_trim_db = 19U;
    assert(qcomaud_spk_eq_validate_blob(&bad) == 0);
    bad = b; bad.pre_gain_q15 = 70000U;
    assert(qcomaud_spk_eq_validate_blob(&bad) == 0);

    /* Unstable IIR poles MUST be rejected (a2 >= 1, 1+a1+a2 <= 0, 1-a1+a2 <= 0) */
    bad = b; bad.stages[0].ma2 = -(int32_t)QCOMAUD_SPK_EQ_QONE; /* a2 = +1.0 */
    assert(qcomaud_spk_eq_validate_blob(&bad) == 0);
    bad = b; bad.stages[0].ma1 = (int32_t)(QCOMAUD_SPK_EQ_QONE * 2LL); bad.stages[0].ma2 = 0; /* 1 + a1 + a2 = -1 */
    assert(qcomaud_spk_eq_validate_blob(&bad) == 0);
    bad = b; bad.stages[0].ma1 = -(int32_t)(QCOMAUD_SPK_EQ_QONE * 2LL); bad.stages[0].ma2 = 0; /* 1 - a1 + a2 = -1 */
    assert(qcomaud_spk_eq_validate_blob(&bad) == 0);

    /* 10-band active config + +15 dB shelf (b0 ~ 5.6x) must validate & process cleanly */
    QCOMAUD_SPK_EQ_BLOB ten = b;
    ten.num_stages = 10U;
    for (uint32_t i = 6U; i < 10U; i++) {
        ten.stages[i].b0 = (int32_t)QCOMAUD_SPK_EQ_QONE;
        ten.stages[i].b1 = 0; ten.stages[i].b2 = 0;
        ten.stages[i].ma1 = 0; ten.stages[i].ma2 = 0;
    }
    assert(qcomaud_spk_eq_validate_blob(&ten) == 1);
    QCOMAUD_SPK_EQ_STATE st;
    qcomaud_spk_eq_reset(&st);
    int16_t buf[192];
    for (int i = 0; i < 192; i++) buf[i] = (int16_t)(i * 100);
    qcomaud_spk_eq_process_blob_s16_stereo(&st, &ten, buf, buf, 96U);
}

int main(void) {
    printf("Testing PixelOS sheng speaker EQ frequency response...\n");
    test_frequency_response();
    printf("Testing CS35L43 tweeter/woofer hardware gain mapping...\n");
    test_tweeter_gain_mapping();
    printf("Testing extremes, silence decay, stereo isolation, bypass...\n");
    test_extremes_silence_and_bypass();
    printf("Testing 312-byte ABI & Jury IIR stability validator...\n");
    test_abi_and_validator();
    printf("ALL test_spk_eq_host PASSED!\n");
    return 0;
}
