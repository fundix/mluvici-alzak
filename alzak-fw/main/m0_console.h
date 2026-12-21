#pragma once

#include "audio_engine.h"

/** The M0 test phrase embedded in the firmware, as MP3 or as WAV. */
void m0_test_clip(audio_format_t format, audio_clip_t *clip);

/** Starts the serial console with the M0 test commands (play, stop, vol, maxgain, loop, stats). */
void m0_console_start(void);
