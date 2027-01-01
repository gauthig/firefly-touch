/*
 * phone_pair -- main_cabinet's PHONES AND LAPTOPS row and pairing screen on
 * the SERVICES HUB card (#154, mockup docs/mockups/main_cabinet_phones.html):
 * what it shows, and when to ask the hub again.
 *
 * Pure C (no LVGL, no ESP), host-tested in main/host_test/test_phone_pair.c.
 * As everywhere, the card shows what the hub REPORTS (PAIR_STATE), never what
 * the panel asked for. A request carries an id and is resent every
 * PP_RESEND_MS until the hub echoes that id, for at most PP_ASK_MS. The hub
 * ignores an id it has already handled, so a repeat never opens a second window
 * or forgets twice.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define PP_RESEND_MS  1000u
#define PP_ASK_MS    10000u
#define PP_LOST_MS   65000u    /* the hub reports every 30 s when idle: two missed = not heard */

/* The hub's states (fw_update.h fw_pair_state_code_t), repeated here so this
 * file needs nothing from the radio side. */
enum {
    PP_HUB_IDLE = 0, PP_HUB_WAITING, PP_HUB_CODE, PP_HUB_PAIRED, PP_HUB_FAILED,
    PP_HUB_TIMED_OUT, PP_HUB_FULL,
};
enum { PP_ACT_OPEN = 1, PP_ACT_CANCEL = 2, PP_ACT_FORGET = 3 };

typedef enum {
    PP_VIEW_NOT_HEARD = 0,     /* no state from the hub lately */
    PP_VIEW_ROW,               /* no pairing under way: the count row */
    PP_VIEW_ASKING,            /* ADD pressed, the hub has not answered yet */
    PP_VIEW_WAITING,           /* window open, no phone yet */
    PP_VIEW_CODE,              /* show the code */
    PP_VIEW_PAIRED,
    PP_VIEW_FAILED,            /* wrong code, the phone gave up, or the hub never answered */
    PP_VIEW_TIMED_OUT,
    PP_VIEW_FULL,
} pp_view_t;

typedef struct {
    bool     heard;
    uint32_t heard_ms;
    uint8_t  state;            /* the hub's */
    uint8_t  secs;
    uint8_t  count;
    uint8_t  max;
    uint16_t hub_req;
    uint32_t code;             /* decrypted by the caller; meaningful in PP_HUB_CODE */

    uint16_t req;              /* our last request id */
    uint8_t  action;
    bool     asking;
    uint32_t ask_ms;
    uint32_t sent_ms;
    bool     sent_once;
    bool     gave_up;          /* the hub never echoed our last request */

    bool     pairing;          /* the pairing screen is up (ADD until DONE / CANCEL) */
    uint8_t  result;           /* a result the hub gave for our request, kept until DONE */
} pp_t;

/* seed: anything that differs between boots (a random number), so a restarted
 * panel never reuses the id the hub handled last. */
void pp_init(pp_t *p, uint32_t seed);

void pp_note_state(pp_t *p, uint8_t state, uint8_t secs, uint8_t count, uint8_t max,
                   uint16_t req, uint32_t code, uint32_t now_ms);

void pp_add(pp_t *p, uint32_t now_ms);      /* ADD, or TRY AGAIN */
void pp_cancel(pp_t *p, uint32_t now_ms);   /* CANCEL while waiting or showing the code */
void pp_done(pp_t *p);                      /* DONE, or the card closed on a result */
void pp_forget(pp_t *p, uint32_t now_ms);   /* the 2 s hold on FORGET ALL */

/* What to send now, if anything (0 = nothing): the action, with *req. */
uint8_t pp_poll(pp_t *p, uint32_t now_ms, uint16_t *req);

pp_view_t pp_view(const pp_t *p, uint32_t now_ms);
