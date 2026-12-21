#pragma once

/* Helpers shared by the storage tests (test_storage_sounds.c, test_storage_recovery.c). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "storage.h"

#define STEST_SOUND_DIR STORAGE_MOUNT_POINT "/sounds"
#define STEST_CATALOG   STORAGE_MOUNT_POINT "/catalog"
#define STEST_TIKET     "A m\xc3\xa1\xc5\xa1 na to tiket?" /* A máš na to tiket? */

/** Size of the embedded test phrase MP3. */
size_t stest_phrase_len(void);

/** Uploads data in 1000-byte chunks; aborts on a write error. */
esp_err_t stest_upload(const char *id, const char *title, const char *category, const uint8_t *data,
                       size_t len);

/** Uploads len bytes of deterministic noise with the id as title. */
esp_err_t stest_upload_noise(const char *id, const char *category, size_t len, uint32_t seed);

/** Asserts that the stored sound holds exactly data and reports its size. */
void stest_assert_content(const char *id, const uint8_t *data, size_t len);

bool stest_file_exists(const char *path);

/** Number of files in the sound directory. */
int stest_sound_files(void);

void stest_write_file(const char *path, const char *content, const char *mode);

/** storage_init, no validator, empty library. */
void stest_setup(void);

/** Removes every sound and the validator; the sound directory must end up empty. */
void stest_teardown(void);
