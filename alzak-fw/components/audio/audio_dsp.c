#include "audio_dsp.h"

int32_t audio_dsp_gain_q15(unsigned volume_pct, unsigned max_gain_pct)
{
    if (volume_pct > 100) {
        volume_pct = 100;
    }
    if (max_gain_pct > 100) {
        max_gain_pct = 100;
    }
    return (int32_t)((uint32_t)AUDIO_DSP_Q15_ONE * volume_pct * max_gain_pct / 10000u);
}

void audio_dsp_begin(audio_dsp_state_t *st, size_t fade_in_samples, int32_t gain_q15)
{
    if (fade_in_samples == 0) {
        fade_in_samples = 1;
    }
    st->env_q15 = 0;
    st->env_step_q15 = (int32_t)((AUDIO_DSP_Q15_ONE + fade_in_samples - 1) / fade_in_samples);
    st->gain_q15 = gain_q15;
}

void audio_dsp_process(audio_dsp_state_t *st, const int16_t *in, int16_t *out_stereo, size_t n,
                       int32_t gain_q15, size_t fade_out_start, size_t fade_out_len)
{
    const int32_t gain_from = st->gain_q15;
    const int32_t gain_delta = gain_q15 - gain_from;
    int32_t env = st->env_q15;

    for (size_t i = 0; i < n; i++) {
        /* Linear gain ramp across the block, so volume changes do not click. */
        int32_t gain = gain_from + (int32_t)(((int64_t)gain_delta * (int64_t)(i + 1)) / (int64_t)n);

        int32_t fade_out = AUDIO_DSP_Q15_ONE;
        if (i >= fade_out_start) {
            size_t k = i - fade_out_start;
            fade_out = k >= fade_out_len
                ? 0
                : (int32_t)(((int64_t)AUDIO_DSP_Q15_ONE * (int64_t)(fade_out_len - 1 - k)) / (int64_t)fade_out_len);
        }

        /* Each factor is at most 1.0 in Q15, so the products stay within int32 and int16. */
        int32_t s = ((int32_t)in[i] * gain) >> 15;
        s = (s * env) >> 15;
        s = (s * fade_out) >> 15;
        out_stereo[2 * i] = (int16_t)s;
        out_stereo[2 * i + 1] = (int16_t)s;

        if (env < AUDIO_DSP_Q15_ONE) {
            env += st->env_step_q15;
            if (env > AUDIO_DSP_Q15_ONE) {
                env = AUDIO_DSP_Q15_ONE;
            }
        }
    }

    st->env_q15 = env;
    st->gain_q15 = gain_q15;
}
