idf_component_register(
    SRCS "audio_engine.c" "audio_dsp.c" "audio_wav.c" "audio_mp3.c" "audio_mp3_validate.c"
         "audio_stream.c" "audio_i2s_sink.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "third_party/minimp3"
    PRIV_REQUIRES esp_driver_i2s esp_timer vfs)  # vfs: file clips are read through VFS paths

# minimp3 (CC0) is vendored from https://github.com/lieff/minimp3
# at commit 1e6bba12c4e0a9dbe6f6df3f2b63948afd408a13 (2026-12-18).
# Decode with -O2 even in debug builds so frames decode well within real time.
set_source_files_properties(audio_mp3.c PROPERTIES COMPILE_OPTIONS "-O2")
