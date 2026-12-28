/*
 * fw_receiver -- the device side of remote updates (#140, step 3).
 *
 * A device that links this takes a new image from the services hub over the
 * signed coach radio: it checks the signed manifest (components/fw_update),
 * writes the pieces in order to its spare app slot, checks the whole image's
 * SHA-256, switches slots and restarts. The new image must then confirm itself
 * with fw_receiver_confirm(); one that resets first, or reports itself
 * unhealthy, is rolled back by the bootloader. Either way the device tells the
 * hub what happened after the restart.
 *
 * Needs, in the project's sdkconfig: CONFIG_FIREFLY_ESPNOW_FW_FRAMES=y (large
 * radio buffers), CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y, and the two-slot
 * partition table. espnow_link_init() must have run first.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t role;               /* FW_ROLE_* of this device */
    uint8_t ver_major;
    uint8_t ver_minor;
    /* Optional: false refuses an update for now (FW_REPLY_BUSY). Called from
     * the receiver's task. NULL = always willing. */
    bool (*can_update)(void);
} fw_receiver_cfg_t;

/* Starts listening for offers. Refuses (and logs why) without a real network
 * key or a spare slot. */
esp_err_t fw_receiver_start(const fw_receiver_cfg_t *cfg);

/* Call once, when the device has shown it works (radio up, its main jobs
 * running). A new image is kept if healthy, rolled back if not; after an
 * update, the outcome is reported to the hub. Harmless on a normal boot. */
void fw_receiver_confirm(bool healthy);

/* The usual way to call fw_receiver_confirm(): from its own task, after 30 s,
 * once a signed frame from another node has been verified and extra_ok (NULL =
 * none) says yes; a new image that gets there by 90 s is kept, otherwise it is
 * rolled back at once. Also logs an error if this unit's bootloader cannot roll
 * back. Call it whether or not fw_receiver_start() succeeded: an image with the
 * wrong key must still roll back. extra_ok runs on that task, once a second. */
void fw_receiver_watch(bool (*extra_ok)(void));

/* One line for the device's periodic report. */
void fw_receiver_describe(char *buf, unsigned cap);

#ifdef __cplusplus
}
#endif
