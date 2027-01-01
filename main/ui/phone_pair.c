/*
 * phone_pair -- see phone_pair.h. Pure C.
 */
#include "phone_pair.h"

#include <string.h>

void pp_init(pp_t *p, uint32_t seed)
{
    memset(p, 0, sizeof(*p));
    p->req = (uint16_t)(seed ^ (seed >> 16));
}

static bool is_result(uint8_t s)
{
    return s == PP_HUB_PAIRED || s == PP_HUB_FAILED || s == PP_HUB_TIMED_OUT || s == PP_HUB_FULL;
}

void pp_note_state(pp_t *p, uint8_t state, uint8_t secs, uint8_t count, uint8_t max,
                   uint16_t req, uint32_t code, uint32_t now_ms)
{
    p->heard = true;
    p->heard_ms = now_ms;
    p->state = state;
    p->secs = secs;
    p->count = count;
    p->max = max;
    p->hub_req = req;
    p->code = code;
    if (p->asking && req == p->req) {
        p->asking = false;
    }
    if (p->pairing && req == p->req && p->action == PP_ACT_OPEN && is_result(state)) {
        p->result = state;
    }
}

static void ask(pp_t *p, uint8_t action, uint32_t now_ms)
{
    p->req++;
    if (p->req == 0u) {
        p->req = 1u;   /* the hub treats 0 as "never asked" */
    }
    p->action = action;
    p->asking = true;
    p->gave_up = false;
    p->ask_ms = now_ms;
    p->sent_once = false;
}

void pp_add(pp_t *p, uint32_t now_ms)
{
    p->pairing = true;
    p->result = 0;
    ask(p, PP_ACT_OPEN, now_ms);
}

void pp_cancel(pp_t *p, uint32_t now_ms)
{
    p->pairing = false;
    p->result = 0;
    ask(p, PP_ACT_CANCEL, now_ms);
}

void pp_done(pp_t *p)
{
    p->pairing = false;
    p->result = 0;
}

void pp_forget(pp_t *p, uint32_t now_ms)
{
    p->pairing = false;
    p->result = 0;
    ask(p, PP_ACT_FORGET, now_ms);
}

uint8_t pp_poll(pp_t *p, uint32_t now_ms, uint16_t *req)
{
    if (!p->asking) {
        return 0u;
    }
    if (now_ms - p->ask_ms >= PP_ASK_MS) {
        p->asking = false;
        p->gave_up = true;
        return 0u;
    }
    if (p->sent_once && now_ms - p->sent_ms < PP_RESEND_MS) {
        return 0u;
    }
    p->sent_once = true;
    p->sent_ms = now_ms;
    *req = p->req;
    return p->action;
}

pp_view_t pp_view(const pp_t *p, uint32_t now_ms)
{
    if (!p->heard || now_ms - p->heard_ms >= PP_LOST_MS) {
        return PP_VIEW_NOT_HEARD;
    }
    if (!p->pairing) {
        return PP_VIEW_ROW;
    }
    switch (p->result) {
    case PP_HUB_PAIRED:    return PP_VIEW_PAIRED;
    case PP_HUB_FAILED:    return PP_VIEW_FAILED;
    case PP_HUB_TIMED_OUT: return PP_VIEW_TIMED_OUT;
    case PP_HUB_FULL:      return PP_VIEW_FULL;
    default: break;
    }
    if (p->gave_up) {
        return PP_VIEW_FAILED;
    }
    if (p->asking || p->hub_req != p->req) {
        return PP_VIEW_ASKING;
    }
    switch (p->state) {
    case PP_HUB_WAITING: return PP_VIEW_WAITING;
    case PP_HUB_CODE:    return PP_VIEW_CODE;
    default:             return PP_VIEW_FAILED;   /* back to idle with no result: it ended */
    }
}
