/*
 * qcom_spk_eq.h - Fixed-point (Q2.30, integer-only) speaker linearization EQ &
 *                 CS35L43 tweeter/woofer balance for Xiaomi Pad 6S Pro (sheng).
 *
 * Acoustic target extracted directly from stock PixelOS/HyperOS sheng configs:
 *   - odm/etc/dolby/dax-default.xml -> <tuning name="speaker_landscape">
 *       * 469..844 Hz enclosure/chassis resonance notch (-6.6 dB @ 469 Hz)
 *       * 141..234 Hz warmth / Dolby Bass Enhancer (+1.9 dB @ 200 Hz)
 *       * 4.7..19.7 kHz harshness & sibilance roll-off (-7.3 dB @ 7.1 kHz,
 *         -11.5 dB @ 9.0 kHz metallic spike, -7.5..-8.3 dB @ 11.25..13.9 kHz)
 *   - odm/firmware/{TRL,TLH,TLL,BLH,BLL,BRL}-cs35l43-dsp1-spk-prot.bin + dtbo.img
 *       * Bus 0 (SeTop, QUP1 SE5): 0x40=TRL(woofer), 0x41=TLH(tweeter), 0x42=TLL(woofer)
 *       * Bus 1 (Se6,   QUP2 SE0): 0x40=BLH(tweeter), 0x41=BLL(woofer), 0x42=BRL(woofer)
 *       * Under raw 2-ch I2S bypass (no Halo DSP 2.5 kHz crossover), trimming the
 *         2 dedicated tweeters (TLH, BLH) by -6 dB hardware AMP_GAIN prevents
 *         full-band bass intermodulation rasp and upper-mid/treble comb glare.
 *
 * Dependency-free C11/MSVC kernel-safe header: ZERO floating-point instructions
 * (safe in ARM64 kernel mode without saving NEON/FP state) and ZERO dynamic
 * allocation.
 */
#ifndef QCOMAUD_SPK_EQ_H
#define QCOMAUD_SPK_EQ_H

#ifndef _STDINT
#include <stdint.h>
#endif
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_MSC_VER)
#define QCOMAUD_EQ_INLINE static __inline
#else
#define QCOMAUD_EQ_INLINE static inline
#endif

#define QCOMAUD_SPK_EQ_STAGES                   6U
#define QCOMAUD_SPK_EQ_MODE_BYPASS              0U
#define QCOMAUD_SPK_EQ_MODE_PIXELOS             1U

/* CS35L43 AMP_GAIN (0x6C04): AMP_GAIN_ZC (bit 10) | AMP_GAIN_PCM (bits 9:5, 0.5 + N*1.0 dB) */
#define QCOMAUD_CS35L43_WOOFER_GAIN_PCM         18U /* +18.5 dB (sheng stock Amp_18p5) */
#define QCOMAUD_CS35L43_TWEETER_TRIM_DEFAULT_DB  6U /* -6.0 dB -> +12.5 dB on TLH/BLH */
#define QCOMAUD_CS35L43_TWEETER_TRIM_MAX_DB     18U

/* Pre-gain = -1.25 dB (round(10^(-1.25/20) * 32768) = 28376) so peak response <= -0.08 dB */
#define QCOMAUD_SPK_EQ_PREGAIN_Q15              28376LL

typedef struct _QCOMAUD_BIQUAD_Q30 {
    int32_t b0;
    int32_t b1;
    int32_t b2;
    int32_t ma1; /* -a1 */
    int32_t ma2; /* -a2 */
} QCOMAUD_BIQUAD_Q30;

typedef struct _QCOMAUD_SPK_EQ_STATE {
    /* Transposed Direct Form II state in Q16 (16 fractional bits below PCM LSB) */
    int64_t z1[2][QCOMAUD_SPK_EQ_STAGES];
    int64_t z2[2][QCOMAUD_SPK_EQ_STAGES];
} QCOMAUD_SPK_EQ_STATE;

/*
 * 6-stage 48 kHz cascaded biquad EQ (Q2.30, scale = 2^30 = 1073741824) fitted to
 * PixelOS sheng odm/etc/dolby/dax-default.xml speaker_landscape:
 *   Stage 0: 70 Hz 2nd-order Butterworth HPF (subsonic excursion protection)
 *   Stage 1: 190 Hz Q=0.90 +2.0 dB peaking (Dolby Bass Enhancer / warmth)
 *   Stage 2: 520 Hz Q=1.10 -6.0 dB peaking (enclosure boxy resonance notch)
 *   Stage 3: 4600 Hz Q=1.40 -2.5 dB peaking (upper-mid presence glare tame)
 *   Stage 4: 9000 Hz Q=1.50 -5.0 dB peaking (piercing 9 kHz metallic spike notch)
 *   Stage 5: 7800 Hz S=0.75 -6.0 dB high-shelf (sibilance & treble smoothing)
 */
static const QCOMAUD_BIQUAD_Q30 g_QcomAudSpkEqCoeffs[QCOMAUD_SPK_EQ_STAGES] = {
    {  1066807320, -2133614641,  1066807320,  2133569856, -1059917602 }, /* HPF 70 Hz Q=0.707 */
    {  1077123520, -2120706579,  1044239124,  2120706579, -1047620820 }, /* Peak 190 Hz Q=0.90 +2.0 dB */
    {  1051330987, -2052862048,  1006295951,  2052862048,  -983885114 }, /* Peak 520 Hz Q=1.10 -6.0 dB */
    {  1022888448, -1434662539,   717940273,  1434662539,  -667086897 }, /* Peak 4600 Hz Q=1.40 -2.5 dB */
    {   936936264,  -582564172,   585377279,   582564172,  -448571719 }, /* Peak 9000 Hz Q=1.50 -5.0 dB */
    {   683858310,  -300147851,    93751761,   836473772,  -240194168 }  /* HighShelf 7800 Hz S=0.75 -6.0 dB */
};

/* Return 1 if (bus_idx, i2c_addr) is one of sheng's 2 dedicated tweeters (TLH or BLH). */
QCOMAUD_EQ_INLINE int qcomaud_cs35l43_is_tweeter(int bus_idx, uint8_t i2c_addr)
{
    if (bus_idx == 0 && i2c_addr == 0x41U) return 1; /* SeTop @0x41 = TLH (Top Left High) */
    if (bus_idx == 1 && i2c_addr == 0x40U) return 1; /* Se6   @0x40 = BLH (Bottom Left High) */
    return 0;
}

/* Compute CS35L43 AMP_GAIN (0x6C04) register value with per-speaker tweeter trim. */
QCOMAUD_EQ_INLINE uint32_t qcomaud_cs35l43_amp_gain_reg(
    int bus_idx,
    uint8_t i2c_addr,
    uint32_t eq_mode,
    uint32_t tweeter_trim_db)
{
    uint32_t pcm = QCOMAUD_CS35L43_WOOFER_GAIN_PCM;
    if (eq_mode != QCOMAUD_SPK_EQ_MODE_BYPASS && qcomaud_cs35l43_is_tweeter(bus_idx, i2c_addr)) {
        uint32_t trim = (tweeter_trim_db > QCOMAUD_CS35L43_TWEETER_TRIM_MAX_DB)
                      ? QCOMAUD_CS35L43_TWEETER_TRIM_MAX_DB
                      : tweeter_trim_db;
        pcm = QCOMAUD_CS35L43_WOOFER_GAIN_PCM - trim;
    }
    return (1U << 10) | (pcm << 5);
}

QCOMAUD_EQ_INLINE void qcomaud_spk_eq_reset(QCOMAUD_SPK_EQ_STATE *st)
{
    if (!st) return;
    for (uint32_t ch = 0U; ch < 2U; ch++) {
        for (uint32_t s = 0U; s < QCOMAUD_SPK_EQ_STAGES; s++) {
            st->z1[ch][s] = 0;
            st->z2[ch][s] = 0;
        }
    }
}

/* Signed arithmetic right shift with half-up rounding, UB-free for negative values. */
QCOMAUD_EQ_INLINE int64_t qcomaud_rshift_round(int64_t v, unsigned int shift)
{
    int64_t half = (int64_t)1 << (shift - 1U);
    if (v >= 0) {
        return (int64_t)(((uint64_t)v + (uint64_t)half) >> shift);
    } else {
        uint64_t mag = (uint64_t)(-(v + 1)) + 1ULL;
        uint64_t q = (mag + (uint64_t)half) >> shift;
        return -(int64_t)q;
    }
}

/*
 * Transparent soft limiter above +/-28672 (-1.16 dBFS) mapping smoothly into [-32767, +32767].
 * For |x| <= 28672 (normal audio), output is bit-exact linear (zero harmonic distortion).
 * Above 28672, uses rational soft knee: knee + (excess * headroom) / (excess + headroom).
 */
QCOMAUD_EQ_INLINE int16_t qcomaud_spk_eq_softclip(int64_t x)
{
    const int64_t knee = 28672LL;
    const int64_t headroom = 4095LL; /* 28672 + 4095 = 32767 */
    if (x > knee) {
        int64_t d = x - knee;
        int64_t out = knee + (d * headroom) / (d + headroom);
        if (out > 32767LL) out = 32767LL;
        return (int16_t)out;
    }
    if (x < -knee) {
        int64_t d = (-x) - knee;
        int64_t out = -(knee + (d * headroom) / (d + headroom));
        if (out < -32767LL) out = -32767LL;
        return (int16_t)out;
    }
    return (int16_t)x;
}

/*
 * Process interleaved 16-bit stereo 48 kHz PCM frames through the 6-stage PixelOS EQ.
 * dst and src may be distinct buffers or identical (in-place safe).
 */
QCOMAUD_EQ_INLINE void qcomaud_spk_eq_process_s16_stereo(
    QCOMAUD_SPK_EQ_STATE *st,
    int16_t *dst,
    const int16_t *src,
    size_t num_frames,
    uint32_t mode)
{
    if (!dst || !src || num_frames == 0U) return;
    if (!st || mode == QCOMAUD_SPK_EQ_MODE_BYPASS) {
        if (dst != src) {
            size_t total_samples = num_frames * 2U;
            for (size_t i = 0U; i < total_samples; i++) {
                dst[i] = src[i];
            }
        }
        return;
    }

    for (size_t f = 0U; f < num_frames; f++) {
        for (uint32_t ch = 0U; ch < 2U; ch++) {
            int64_t s_in = (int64_t)src[f * 2U + ch];
            /* Scale by -1.25 dB pre-gain (Q15) and promote to Q16: ((s * 28376) << 1) */
            int64_t x = (s_in * QCOMAUD_SPK_EQ_PREGAIN_Q15) * 2LL;

            for (uint32_t k = 0U; k < QCOMAUD_SPK_EQ_STAGES; k++) {
                const QCOMAUD_BIQUAD_Q30 *c = &g_QcomAudSpkEqCoeffs[k];
                int64_t y = qcomaud_rshift_round((int64_t)c->b0 * x, 30U) + st->z1[ch][k];
                int64_t nz1 = qcomaud_rshift_round((int64_t)c->b1 * x + (int64_t)c->ma1 * y, 30U) + st->z2[ch][k];
                int64_t nz2 = qcomaud_rshift_round((int64_t)c->b2 * x + (int64_t)c->ma2 * y, 30U);
                st->z1[ch][k] = nz1;
                st->z2[ch][k] = nz2;
                x = y;
            }

            int64_t s_out = qcomaud_rshift_round(x, 16U);
            dst[f * 2U + ch] = qcomaud_spk_eq_softclip(s_out);
        }
    }
}

#ifdef __cplusplus
}
#endif

#endif /* QCOMAUD_SPK_EQ_H */
