/*
 * update_net -- main_cabinet's UPDATE NETWORK card (#140 step 5): what it
 * shows, and when to ask the hub again.
 *
 * Pure C (no LVGL, no ESP), host-tested in main/host_test/test_update_net.c.
 * As with the lights, the card shows only what the hub REPORTS (NET_STATE),
 * never what the panel asked for. A request is a broadcast with no radio-level
 * retry, so it is repeated every UNET_RESEND_MS until the hub's state matches,
 * for at most UNET_ASK_MS.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define UNET_RESEND_MS   1000u    /* ask again this often... */
#define UNET_ASK_MS     10000u    /* ...for this long, then give up */
#define UNET_LOST_MS    65000u    /* the hub says its state every 30 s while off: two missed = not heard */

typedef enum {
    UNET_VIEW_NOT_HEARD = 0,   /* no state from the hub, or none for UNET_LOST_MS */
    UNET_VIEW_OFF,
    UNET_VIEW_ASKING,          /* a request is out and the hub has not caught up */
    UNET_VIEW_ON,
} unet_view_t;

typedef enum {
    UNET_SEND_NONE = 0,
    UNET_SEND_ON,
    UNET_SEND_OFF,
} unet_send_t;

/* Zero-initialise. */
typedef struct {
    bool     heard;
    bool     on;
    bool     busy;
    uint16_t minutes;
    uint32_t heard_ms;
    bool     asking;
    bool     want_on;
    uint32_t ask_ms;
    uint32_t sent_ms;
    bool     sent_once;
} unet_t;

/* A NET_STATE from the hub. Ends a request it satisfies. */
void unet_note_state(unet_t *u, bool on, bool busy, uint16_t minutes, uint32_t now_ms);

/* The hold (on) or the tap (off). */
void unet_request(unet_t *u, bool on, uint32_t now_ms);

/* What to send now, if anything: the first request at once, then every
 * UNET_RESEND_MS until the hub agrees or UNET_ASK_MS has passed. */
unet_send_t unet_poll(unet_t *u, uint32_t now_ms);

unet_view_t unet_view(const unet_t *u, uint32_t now_ms);

/* Minutes left as last reported, for the chip; 0 unless ON. */
uint16_t unet_minutes(const unet_t *u, uint32_t now_ms);
