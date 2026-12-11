/*
 * qcom_spk_eq.h - Dynamic 10-band fixed-point (Q5.27, integer-only) parametric EQ,
 *                 Jury IIR stability validator, and CS35L43 tweeter/woofer balance
 *                 for Xiaomi Pad 6S Pro (sheng).
 *
 * Default preset extracted directly from stock PixelOS/HyperOS sheng configs:
 *   - odm/etc/dolby/dax-default.xml -> <tuning name="speaker_landscape">
 *   - odm/firmware/{TRL,TLH,TLL,BLH,BLL,BRL}-cs35l43-dsp1-spk-prot.bin + dtbo.img
 *
 * Live user-mode control (ShengSurfaceMode.exe Pro EQ UI) updates all 10 bands,
 * pre-gain, soft-limiter, bypass, and CS35L43 hardware tweeter gain in real time
 * via \\.\WinShengAudioEq IOCTLs with optional registry persistence.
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

#define QCOMAUD_SPK_EQ_MAGIC                    0x31514551U /* 'QEQ1' */
#define QCOMAUD_SPK_EQ_VERSION                  1U
#define QCOMAUD_SPK_EQ_MAX_STAGES               10U
#define QCOMAUD_SPK_EQ_QSHIFT                   27U
#define QCOMAUD_SPK_EQ_QONE                     134217728LL /* 1 << 27 (Q5.27) */

#define QCOMAUD_SPK_EQ_MODE_BYPASS              0U
#define QCOMAUD_SPK_EQ_MODE_ACTIVE              1U
#define QCOMAUD_SPK_EQ_MODE_PIXELOS             1U

#define QCOMAUD_SPK_EQ_FLAG_PERSIST             0x00000001U
#define QCOMAUD_SPK_EQ_FLAG_SOFTCLIP            0x00000002U

/* Filter metadata types (for UI readback; DSP runs exact Q5.27 biquad coeffs) */
#define QCOMAUD_EQ_FILTER_BYPASS                0U
#define QCOMAUD_EQ_FILTER_PEAKING               1U
#define QCOMAUD_EQ_FILTER_LOWSHELF              2U
#define QCOMAUD_EQ_FILTER_HIGHSHELF             3U
#define QCOMAUD_EQ_FILTER_HIGHPASS              4U
#define QCOMAUD_EQ_FILTER_LOWPASS               5U

/* Preset IDs */
#define QCOMAUD_EQ_PRESET_PIXELOS               0U
#define QCOMAUD_EQ_PRESET_VOCAL                 1U
#define QCOMAUD_EQ_PRESET_RHYTHM                2U
#define QCOMAUD_EQ_PRESET_CINEMA                3U
#define QCOMAUD_EQ_PRESET_SOFT                  4U
#define QCOMAUD_EQ_PRESET_BYPASS                5U
#define QCOMAUD_EQ_PRESET_CUSTOM                255U

/* CS35L43 AMP_GAIN (0x6C04): AMP_GAIN_ZC (bit 10) | AMP_GAIN_PCM (bits 9:5, 0.5 + N*1.0 dB) */
#define QCOMAUD_CS35L43_WOOFER_GAIN_PCM         18U /* +18.5 dB (sheng stock Amp_18p5) */
#define QCOMAUD_CS35L43_TWEETER_TRIM_DEFAULT_DB  6U /* -6.0 dB -> +12.5 dB on TLH/BLH */
#define QCOMAUD_CS35L43_TWEETER_TRIM_MAX_DB     18U

/* Default pre-gain = -1.25 dB (round(10^(-1.25/20) * 32768) = 28376) */
#define QCOMAUD_SPK_EQ_PREGAIN_Q15              28376U

/* IOCTL codes for \\.\WinShengAudioEq (FILE_DEVICE_UNKNOWN = 0x22, METHOD_BUFFERED = 0) */
#define IOCTL_WINSHENG_AUD_GET_EQ               0x00222004U
#define IOCTL_WINSHENG_AUD_SET_EQ               0x00222008U
#define IOCTL_WINSHENG_AUD_RESET_EQ             0x0022200CU

typedef struct _QCOMAUD_BIQUAD_Q27 {
    int32_t b0;
    int32_t b1;
    int32_t b2;
    int32_t ma1; /* -a1 */
    int32_t ma2; /* -a2 */
} QCOMAUD_BIQUAD_Q27; /* 20 bytes */

typedef struct _QCOMAUD_EQ_BAND_META {
    uint8_t  type;        /* QCOMAUD_EQ_FILTER_* */
    uint8_t  enabled;     /* 0 or 1 */
    uint16_t freq_hz;     /* 20..22000 Hz */
    int16_t  gain_db_x10; /* -180..+180 (-18.0..+18.0 dB) */
    uint16_t q_x100;      /* 20..1200 (0.20..12.00) */
} QCOMAUD_EQ_BAND_META; /* 8 bytes */

/* Fixed 312-byte ABI shared across QcomAudio.sys (IOCTL + REG_BINARY) and ShengSurfaceMode.exe */
typedef struct _QCOMAUD_SPK_EQ_BLOB {
    uint32_t             magic;
    uint32_t             version;
    uint32_t             flags;
    uint32_t             mode;
    uint32_t             tweeter_trim_db;
    uint32_t             pre_gain_q15;
    uint32_t             num_stages;
    uint32_t             preset_id;
    QCOMAUD_BIQUAD_Q27   stages[QCOMAUD_SPK_EQ_MAX_STAGES];
    QCOMAUD_EQ_BAND_META meta[QCOMAUD_SPK_EQ_MAX_STAGES];
} QCOMAUD_SPK_EQ_BLOB; /* 32 + 200 + 80 = 312 bytes */

typedef struct _QCOMAUD_SPK_EQ_STATE {
    /* Transposed Direct Form II state in Q16 (16 fractional bits below PCM LSB) */
    int64_t z1[2][QCOMAUD_SPK_EQ_MAX_STAGES];
    int64_t z2[2][QCOMAUD_SPK_EQ_MAX_STAGES];
} QCOMAUD_SPK_EQ_STATE;

/* Default 6-stage PixelOS sheng speaker_landscape Q5.27 coefficients */
static const QCOMAUD_BIQUAD_Q27 g_QcomAudPixelOsStages[6] = {
    {  133350915, -266701830,  133350915,  266696232, -132489700 }, /* HP 70 Hz Q=0.71 */
    {  134640440, -265088322,  130529890,  265088322, -130952602 }, /* PK 190 Hz +2.0 dB Q=0.90 */
    {  131416373, -256607756,  125786994,  256607756, -122985639 }, /* PK 520 Hz -6.0 dB Q=1.10 */
    {  127861056, -179332817,   89742534,  179332817,  -83385862 }, /* PK 4600 Hz -2.5 dB Q=1.40 */
    {  117117033,  -72820521,   73172160,   72820521,  -56071465 }, /* PK 9000 Hz -5.0 dB Q=1.50 */
    {   84724778,  -40498651,   20197376,  112864575,  -43070350 }  /* HS 7800 Hz -6.0 dB Q=0.75 */
};

static const QCOMAUD_EQ_BAND_META g_QcomAudPixelOsMeta[QCOMAUD_SPK_EQ_MAX_STAGES] = {
    { QCOMAUD_EQ_FILTER_HIGHPASS,  1U,    70U,    0,  71U },
    { QCOMAUD_EQ_FILTER_PEAKING,   1U,   190U,   20,  90U },
    { QCOMAUD_EQ_FILTER_PEAKING,   1U,   520U,  -60, 110U },
    { QCOMAUD_EQ_FILTER_PEAKING,   1U,  4600U,  -25, 140U },
    { QCOMAUD_EQ_FILTER_PEAKING,   1U,  9000U,  -50, 150U },
    { QCOMAUD_EQ_FILTER_HIGHSHELF, 1U,  7800U,  -60,  75U },
    { QCOMAUD_EQ_FILTER_PEAKING,   0U,   120U,    0, 100U },
    { QCOMAUD_EQ_FILTER_PEAKING,   0U,  1000U,    0, 100U },
    { QCOMAUD_EQ_FILTER_PEAKING,   0U,  2500U,    0, 100U },
    { QCOMAUD_EQ_FILTER_PEAKING,   0U, 14000U,    0, 100U }
};

QCOMAUD_EQ_INLINE void qcomaud_spk_eq_init_pixelos_default(QCOMAUD_SPK_EQ_BLOB *blob)
{
    if (!blob) return;
    uint8_t *p = (uint8_t *)blob;
    for (size_t i = 0U; i < sizeof(QCOMAUD_SPK_EQ_BLOB); i++) p[i] = 0U;

    blob->magic           = QCOMAUD_SPK_EQ_MAGIC;
    blob->version         = QCOMAUD_SPK_EQ_VERSION;
    blob->flags           = QCOMAUD_SPK_EQ_FLAG_SOFTCLIP;
    blob->mode            = QCOMAUD_SPK_EQ_MODE_ACTIVE;
    blob->tweeter_trim_db = QCOMAUD_CS35L43_TWEETER_TRIM_DEFAULT_DB;
    blob->pre_gain_q15    = QCOMAUD_SPK_EQ_PREGAIN_Q15;
    blob->num_stages      = 6U;
    blob->preset_id       = QCOMAUD_EQ_PRESET_PIXELOS;
    for (uint32_t i = 0U; i < 6U; i++) {
        blob->stages[i] = g_QcomAudPixelOsStages[i];
    }
    for (uint32_t i = 6U; i < QCOMAUD_SPK_EQ_MAX_STAGES; i++) {
        blob->stages[i].b0 = (int32_t)QCOMAUD_SPK_EQ_QONE;
    }
    for (uint32_t i = 0U; i < QCOMAUD_SPK_EQ_MAX_STAGES; i++) {
        blob->meta[i] = g_QcomAudPixelOsMeta[i];
    }
}

/*
 * Strict Jury IIR stability + bounds validator for untrusted user-mode EQ blobs.
 * Every active biquad must have all poles strictly inside the unit circle (|z| < 1):
 *   |a2| < 1,  1 + a1 + a2 > 0,  1 - a1 + a2 > 0
 * where ma1 = -a1 and ma2 = -a2 in Q5.27.
 */
QCOMAUD_EQ_INLINE int qcomaud_spk_eq_validate_blob(const QCOMAUD_SPK_EQ_BLOB *blob)
{
    if (!blob) return 0;
    if (blob->magic != QCOMAUD_SPK_EQ_MAGIC) return 0;
    if (blob->version != QCOMAUD_SPK_EQ_VERSION) return 0;
    if (blob->mode > QCOMAUD_SPK_EQ_MODE_ACTIVE) return 0;
    if (blob->tweeter_trim_db > QCOMAUD_CS35L43_TWEETER_TRIM_MAX_DB) return 0;
    if (blob->pre_gain_q15 > 65536U) return 0; /* max +6 dB */
    if (blob->num_stages > QCOMAUD_SPK_EQ_MAX_STAGES) return 0;

    const int64_t one = QCOMAUD_SPK_EQ_QONE;
    const int64_t max_b = one * 15LL; /* safely within Q5.27 [-16, +16) */
    for (uint32_t i = 0U; i < blob->num_stages; i++) {
        const QCOMAUD_BIQUAD_Q27 *c = &blob->stages[i];
        int64_t b0  = (int64_t)c->b0;
        int64_t b1  = (int64_t)c->b1;
        int64_t b2  = (int64_t)c->b2;
        int64_t ma1 = (int64_t)c->ma1;
        int64_t ma2 = (int64_t)c->ma2;
        if (b0 < -max_b || b0 > max_b || b1 < -max_b || b1 > max_b || b2 < -max_b || b2 > max_b) {
            return 0;
        }
        /* Jury stability criterion with small safety margin from unit circle */
        int64_t a1 = -ma1;
        int64_t a2 = -ma2;
        if (a2 <= -(one - 16LL) || a2 >= (one - 16LL)) return 0;
        if ((one + a1 + a2) <= 16LL) return 0;
        if ((one - a1 + a2) <= 16LL) return 0;
    }
    return 1;
}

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
        for (uint32_t s = 0U; s < QCOMAUD_SPK_EQ_MAX_STAGES; s++) {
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

/* Transparent soft limiter above +/-28672 (-1.16 dBFS) smoothly asymptotically capping at +/-32767. */
QCOMAUD_EQ_INLINE int16_t qcomaud_spk_eq_softclip(int64_t x)
{
    const int64_t knee = 28672LL;
    const int64_t headroom = 4095LL;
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

QCOMAUD_EQ_INLINE int16_t qcomaud_spk_eq_hardclip(int64_t x)
{
    if (x > 32767LL) return 32767;
    if (x < -32768LL) return -32768;
    return (int16_t)x;
}

/*
 * Process interleaved 16-bit stereo 48 kHz PCM frames through an active QCOMAUD_SPK_EQ_BLOB.
 * dst and src may be distinct buffers or identical (in-place safe).
 */
QCOMAUD_EQ_INLINE void qcomaud_spk_eq_process_blob_s16_stereo(
    QCOMAUD_SPK_EQ_STATE *st,
    const QCOMAUD_SPK_EQ_BLOB *cfg,
    int16_t *dst,
    const int16_t *src,
    size_t num_frames)
{
    if (!dst || !src || num_frames == 0U) return;
    if (!st || !cfg || cfg->mode == QCOMAUD_SPK_EQ_MODE_BYPASS) {
        if (dst != src) {
            size_t total_samples = num_frames * 2U;
            for (size_t i = 0U; i < total_samples; i++) {
                dst[i] = src[i];
            }
        }
        return;
    }

    uint32_t nstages = (cfg->num_stages > QCOMAUD_SPK_EQ_MAX_STAGES)
                     ? QCOMAUD_SPK_EQ_MAX_STAGES
                     : cfg->num_stages;
    int64_t pre_q15 = (int64_t)cfg->pre_gain_q15;
    int use_softclip = ((cfg->flags & QCOMAUD_SPK_EQ_FLAG_SOFTCLIP) != 0U) ? 1 : 0;

    for (size_t f = 0U; f < num_frames; f++) {
        for (uint32_t ch = 0U; ch < 2U; ch++) {
            int64_t s_in = (int64_t)src[f * 2U + ch];
            /* Scale by pre-gain (Q15) and promote to Q16: ((s * pre_q15) * 2) */
            int64_t x = (s_in * pre_q15) * 2LL;

            for (uint32_t k = 0U; k < nstages; k++) {
                const QCOMAUD_BIQUAD_Q27 *c = &cfg->stages[k];
                int64_t y = qcomaud_rshift_round((int64_t)c->b0 * x, QCOMAUD_SPK_EQ_QSHIFT) + st->z1[ch][k];
                int64_t nz1 = qcomaud_rshift_round((int64_t)c->b1 * x + (int64_t)c->ma1 * y, QCOMAUD_SPK_EQ_QSHIFT) + st->z2[ch][k];
                int64_t nz2 = qcomaud_rshift_round((int64_t)c->b2 * x + (int64_t)c->ma2 * y, QCOMAUD_SPK_EQ_QSHIFT);
                st->z1[ch][k] = nz1;
                st->z2[ch][k] = nz2;
                x = y;
            }

            int64_t s_out = qcomaud_rshift_round(x, 16U);
            dst[f * 2U + ch] = use_softclip ? qcomaud_spk_eq_softclip(s_out) : qcomaud_spk_eq_hardclip(s_out);
        }
    }
}

/* Backwards-compatible wrapper using default PixelOS EQ curve */
QCOMAUD_EQ_INLINE void qcomaud_spk_eq_process_s16_stereo(
    QCOMAUD_SPK_EQ_STATE *st,
    int16_t *dst,
    const int16_t *src,
    size_t num_frames,
    uint32_t mode)
{
    QCOMAUD_SPK_EQ_BLOB def;
    qcomaud_spk_eq_init_pixelos_default(&def);
    def.mode = mode;
    qcomaud_spk_eq_process_blob_s16_stereo(st, &def, dst, src, num_frames);
}

#ifdef __cplusplus
}
#endif

#endif /* QCOMAUD_SPK_EQ_H */
