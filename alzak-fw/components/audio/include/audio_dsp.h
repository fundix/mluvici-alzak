#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_DSP_Q15_ONE 32767

/** Q15 gain for volume_pct (0-100) of a calibrated maximum of max_gain_pct (0-100 % of full scale). */
int32_t audio_dsp_gain_q15(unsigned volume_pct, unsigned max_gain_pct);

typedef struct {
    int32_t env_q15;      /* fade-in envelope, 0 .. AUDIO_DSP_Q15_ONE */
    int32_t env_step_q15; /* envelope increase per sample */
    int32_t gain_q15;     /* gain reached at the end of the previous block */
} audio_dsp_state_t;

/** Starts a clip: the envelope begins at 0 and reaches full level after fade_in_samples. */
void audio_dsp_begin(audio_dsp_state_t *st, size_t fade_in_samples, int32_t gain_q15);

/**
 * Turns n mono samples into n stereo frames (left = right) in out_stereo.
 * Applies the fade-in envelope and ramps the gain linearly from the previous block's gain
 * to gain_q15. From sample fade_out_start the level falls linearly to zero over fade_out_len
 * samples; later samples are zero. Pass fade_out_start >= n for no fade-out.
 */
void audio_dsp_process(audio_dsp_state_t *st, const int16_t *in, int16_t *out_stereo, size_t n,
                       int32_t gain_q15, size_t fade_out_start, size_t fade_out_len);

#ifdef __cplusplus
}
#endif
