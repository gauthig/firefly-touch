/*
 * The services hub's internal interfaces (#140).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "fw_update.h"

/* The hub's own firmware version. MAJOR follows main/firefly_version.h. */
#define HUB_FW_MAJOR 2u
#define HUB_FW_MINOR 17u  /* 2.07: resend back-off; 2.08: encrypted pieces, refused piece resent at once, waits for the report after a lost last answer, health-based self-confirm, image name check (#140 review); 2.09: waits 180 s for the restart report, so a rollback is reported (#140); 2.10: main_cabinet's UPDATE NETWORK -- NET_CMD turns the network on/off, NET_STATE says so (#140 step 5); 2.11: Bluetooth LE range test, NimBLE (#151); 2.12: on the RV-C bus at 0x86 (#152), Bluetooth power a setting, +9 dBm; 2.13: Bluetooth power set through the S3's per-connection API (2.12 logged "did not take +9 dBm"); 2.14: the phone's Bluetooth service -- pairing from main_cabinet, app secret, lights and readings (#154); 2.15: a HELLO on a live link starts the handshake over, no drop while a code is typed; 2.16: status paced to leave buffers for the phone's writes, status waits for the app's SYNC (#154); 2.17: SYNC command */

/* hub_main.c */
const uint8_t *hub_key(void);            /* NULL when only the test key is set */
void hub_window_upload(bool busy);
uint32_t hub_window_minutes_left(void);
const char *hub_role_name(uint8_t role);
/* Updating the hub itself: whether this manifest may be installed here, and
 * installing it (restarts on success, does not return). */
fw_check_t hub_self_check(const fw_manifest_t *m);
esp_err_t hub_self_install(const fw_manifest_t *m, const uint8_t *image);

/* hub_send.c: passes one image to a device over the coach radio. */
esp_err_t hub_send_start(void);
bool hub_send_busy(void);
/* Takes ownership of image (heap) on success. */
bool hub_send_begin(const uint8_t manifest[FW_MANIFEST_LEN], const fw_manifest_t *m, uint8_t *image);
/* The transfer's state as JSON, for /status and the laptop tool. */
void hub_send_status_json(char *buf, size_t cap);

/* hub_web.c */
esp_err_t hub_web_start(void);

/* hub_ble.c: the phone link (#142). */
esp_err_t hub_ble_start(void);
bool hub_ble_up(void);
/* Bluetooth transmit power, +3 to +20 dBm; stored, applied at once. */
bool hub_ble_set_power(int dbm);
int hub_ble_power_dbm(void);
void hub_ble_report(void);
/* Pairing (#154): main_cabinet's PAIR_CMD, or USB ("ble pair" / "ble forget"). */
void hub_ble_pair_cmd(const fw_pair_cmd_t *c);
void hub_ble_pair_usb(bool forget);
