#pragma once

/*
 * Hooks for the storage unit tests (tests/unit_test_app/main/test_storage.c).
 * Firmware code must not use them.
 */

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Simulates a power loss or reboot: unmounts LittleFS, closes the NVS handle and forgets all
 * RAM state, including the validator. A running upload is cut off as if the power failed: its
 * file stays on flash and its handle is freed, so the caller must not use it again.
 * storage_init() then mounts, scans and cleans up like at boot.
 */
esp_err_t storage_test_deinit(void);

/** Number of NVS values storage has written since storage_init(). */
uint32_t storage_test_nvs_writes(void);

#ifdef __cplusplus
}
#endif
