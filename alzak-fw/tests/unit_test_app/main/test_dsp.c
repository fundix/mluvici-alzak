#include <stdlib.h>
#include "audio_dsp.h"
#include "unity.h"

#define N 256

static int16_t s_in[N];
static int16_t s_out[2 * N];

static void fill(int16_t value)
{
    for (size_t i = 0; i < N; i++) {
        s_in[i] = value;
    }
}

TEST_CASE("dsp: gain q15", "[dsp]")
{
    TEST_ASSERT_EQUAL_INT32(32767, audio_dsp_gain_q15(100, 100));
    TEST_ASSERT_EQUAL_INT32(0, audio_dsp_gain_q15(0, 100));
    TEST_ASSERT_EQUAL_INT32(4095, audio_dsp_gain_q15(25, 50)); /* default volume of default max */
    TEST_ASSERT_EQUAL_INT32(32767, audio_dsp_gain_q15(250, 180)); /* clamped */
}

TEST_CASE("dsp: fade in starts silent and duplicates channels", "[dsp]")
{
    audio_dsp_state_t st;
    fill(10000);
    audio_dsp_begin(&st, 160, AUDIO_DSP_Q15_ONE);
    audio_dsp_process(&st, s_in, s_out, N, AUDIO_DSP_Q15_ONE, N, 0);

    TEST_ASSERT_EQUAL_INT16(0, s_out[0]);
    for (size_t i = 0; i < N; i++) {
        TEST_ASSERT_EQUAL_INT16(s_out[2 * i], s_out[2 * i + 1]);
    }
    for (size_t i = 1; i < 160; i++) {
        TEST_ASSERT_TRUE(s_out[2 * i] >= s_out[2 * (i - 1)]);
    }
    TEST_ASSERT_INT_WITHIN(300, 5000, s_out[2 * 80]);
    TEST_ASSERT_INT_WITHIN(5, 10000, s_out[2 * 200]);
}

TEST_CASE("dsp: fade out tail ends at zero", "[dsp]")
{
    audio_dsp_state_t st;
    fill(-12000);
    audio_dsp_begin(&st, 1, AUDIO_DSP_Q15_ONE);
    audio_dsp_process(&st, s_in, s_out, N, AUDIO_DSP_Q15_ONE, N - 160, 160);

    TEST_ASSERT_INT_WITHIN(5, -12000, s_out[2 * 50]);
    TEST_ASSERT_EQUAL_INT16(0, s_out[2 * (N - 1)]);
    for (size_t i = N - 160 + 1; i < N; i++) {
        TEST_ASSERT_TRUE(abs(s_out[2 * i]) <= abs(s_out[2 * (i - 1)]));
    }
}

TEST_CASE("dsp: stop fade silences the rest", "[dsp]")
{
    audio_dsp_state_t st;
    fill(8000);
    audio_dsp_begin(&st, 1, AUDIO_DSP_Q15_ONE);
    audio_dsp_process(&st, s_in, s_out, N, AUDIO_DSP_Q15_ONE, N, 0); /* past the fade-in */
    audio_dsp_process(&st, s_in, s_out, N, AUDIO_DSP_Q15_ONE, 0, 128);

    TEST_ASSERT_INT_WITHIN(80, 8000 * 127 / 128, s_out[0]);
    for (size_t i = 127; i < N; i++) {
        TEST_ASSERT_EQUAL_INT16(0, s_out[2 * i]);
    }
}

TEST_CASE("dsp: gain change ramps across block", "[dsp]")
{
    audio_dsp_state_t st;
    fill(16000);
    audio_dsp_begin(&st, 1, AUDIO_DSP_Q15_ONE);
    audio_dsp_process(&st, s_in, s_out, N, AUDIO_DSP_Q15_ONE, N, 0);
    audio_dsp_process(&st, s_in, s_out, N, 0, N, 0); /* volume to zero */

    TEST_ASSERT_INT_WITHIN(200, 16000, s_out[0]);
    TEST_ASSERT_INT_WITHIN(200, 8000, s_out[2 * (N / 2)]);
    TEST_ASSERT_EQUAL_INT16(0, s_out[2 * (N - 1)]);
}

TEST_CASE("dsp: full scale does not overflow", "[dsp]")
{
    audio_dsp_state_t st;
    fill(-32768);
    audio_dsp_begin(&st, 1, AUDIO_DSP_Q15_ONE);
    audio_dsp_process(&st, s_in, s_out, N, AUDIO_DSP_Q15_ONE, N, 0);
    TEST_ASSERT_TRUE(s_out[2 * 100] < -32000);
    fill(32767);
    audio_dsp_process(&st, s_in, s_out, N, AUDIO_DSP_Q15_ONE, N, 0);
    TEST_ASSERT_TRUE(s_out[2 * 100] > 32000);
}
