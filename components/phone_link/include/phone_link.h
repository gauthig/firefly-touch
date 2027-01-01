/*
 * phone_link -- the messages between the services hub and the phone app over
 * Bluetooth LE, and the rules for letting an app in (#142, #154). Pure C, no
 * ESP dependencies; host-tested in host_test/. Spec: docs/SPEC-phone-app.md §5.
 *
 * Three GATT characteristics, all on an encrypted, bonded link:
 *   session  app writes HELLO / SET_SECRET / ANSWER; hub indicates CHALLENGE / RESULT
 *   command  app writes one command (DIMMER, SWEEP, HVAC, TIME, POWER)
 *   status   hub notifies CATALOG, LIGHT, TANK, DGN, LINK
 * Each message is a 1-byte type and a fixed-length payload, little-endian.
 * Decoders accept exactly the right length and nothing else.
 *
 * No typed PIN (owner, 2027-01-01). A bond belongs to the whole phone, so any
 * app on it could connect; the Firefly app proves itself with a secret it set
 * in the first 10 minutes after pairing, answering a fresh challenge on every
 * connect with HMAC-SHA256(secret, challenge).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PL_PROTOCOL_VERSION 1u
#define PL_SECRET_LEN       32u
#define PL_CHALLENGE_LEN    16u
#define PL_ANSWER_LEN       32u
#define PL_SECRET_WINDOW_MS (10u * 60u * 1000u)   /* after pairing */
#define PL_NAME_MAX         20u
#define PL_MAX_MSG          (3u + 2u + 2u + PL_NAME_MAX + 1u)   /* the largest: CATALOG */

/* ------------------------------------------------------------- session -- */

typedef enum {
    PL_SES_HELLO      = 0x01,  /* app -> hub: protocol version, role */
    PL_SES_SET_SECRET = 0x02,  /* app -> hub: 32 bytes */
    PL_SES_ANSWER     = 0x03,  /* app -> hub: 32 bytes */
    PL_SES_CHALLENGE  = 0x81,  /* hub -> app: 16 bytes */
    PL_SES_RESULT     = 0x82,  /* hub -> app: pl_result_t */
} pl_session_type_t;

typedef enum {
    PL_ROLE_NONE   = 0,        /* bonded, not yet declared */
    PL_ROLE_PHONE  = 1,        /* control and status, needs the secret */
    PL_ROLE_LAPTOP = 2,        /* updates only, no secret: images are signed anyway */
} pl_role_t;

typedef enum {
    PL_RES_OK            = 0,  /* answer right: the status stream starts */
    PL_RES_WRONG         = 1,  /* wrong answer: the hub disconnects */
    PL_RES_NEED_SECRET   = 2,  /* fresh pairing: send SET_SECRET now */
    PL_RES_PAIR_AGAIN    = 3,  /* no secret and too late to set one: forget and pair again */
    PL_RES_REFUSED       = 4,  /* a message out of turn, or a bad one */
    PL_RES_LAPTOP_OK     = 5,  /* laptop role: updates only */
    PL_RES_OLD_PROTOCOL  = 6,  /* the app is older than the hub understands */
} pl_result_t;

/* What the hub keeps per bond (in NVS). */
typedef struct {
    uint8_t role;                      /* pl_role_t */
    bool    has_secret;
    uint8_t secret[PL_SECRET_LEN];
} pl_bond_t;

typedef enum {
    PL_STEP_NONE = 0,          /* nothing to send */
    PL_STEP_RESULT,            /* send RESULT out.result */
    PL_STEP_CHALLENGE,         /* send a CHALLENGE (pl_session_challenge) */
    PL_STEP_RESULT_THEN_DROP,  /* send RESULT, then disconnect */
    PL_STEP_SAVE_AND_CHALLENGE, /* store the bond, RESULT, then CHALLENGE */
    PL_STEP_SAVE_AND_RESULT,   /* store the bond, then send RESULT */
} pl_step_t;

typedef struct {
    pl_bond_t bond;
    bool      fresh;           /* paired on this connection or within the window */
    uint32_t  paired_ms;
    bool      helloed;
    bool      challenge_live;  /* a challenge is out and unanswered: one answer only */
    uint8_t   challenge[PL_CHALLENGE_LEN];
    bool      authed;          /* phone: answered right; laptop: declared */
} pl_session_t;

/* A new encrypted connection. fresh: the bond was made less than
 * PL_SECRET_WINDOW_MS ago (paired_ms when). */
void pl_session_begin(pl_session_t *s, const pl_bond_t *bond, bool fresh, uint32_t paired_ms);

/* The app's session write. Fills *result for a RESULT step. */
pl_step_t pl_session_write(pl_session_t *s, const uint8_t *msg, size_t len, uint32_t now_ms,
                           uint8_t *result);

/* Store a fresh random challenge (the hub's RNG) and build the message. */
size_t pl_session_challenge(pl_session_t *s, const uint8_t random[PL_CHALLENGE_LEN],
                            uint8_t out[1u + PL_CHALLENGE_LEN]);

/* Phone commands: only after the right answer. Laptops never. */
bool pl_session_may_command(const pl_session_t *s);

/* The app's side: the answer to a challenge. */
void pl_answer(const uint8_t secret[PL_SECRET_LEN], const uint8_t challenge[PL_CHALLENGE_LEN],
               uint8_t out[PL_ANSWER_LEN]);

size_t pl_encode_result(uint8_t result, uint8_t out[2]);

/* ------------------------------------------------------------- status -- */

typedef enum {
    PL_MSG_CATALOG = 0x41,     /* index, count, n, inst[2], inside, name_len, name */
    PL_MSG_LIGHT   = 0x42,     /* instance, level 0-200, on */
    PL_MSG_TANK    = 0x43,     /* the TANK_STATUS 8 bytes */
    PL_MSG_DGN     = 0x44,     /* DGN low byte (0xC0-0xCF), its 8 bytes */
    PL_MSG_LINK    = 0x45,     /* flags, hub major, minor, power dBm */
} pl_msg_type_t;

#define PL_LINK_G6      0x01u  /* the G6 is heard on the bus */
#define PL_LINK_GATEWAY 0x02u  /* the gateway's heartbeat is heard */
#define PL_LINK_UPDATES 0x04u  /* the update network is on */

typedef struct {
    uint8_t     inst[2];       /* second 0 if one instance */
    bool        inside;
    const char *name;
} pl_light_t;

/* The coach's lights, inside first (same order as main/ui/coach_lights.c). */
uint8_t pl_catalog_count(void);
const pl_light_t *pl_catalog_get(uint8_t index);

size_t pl_encode_catalog(uint8_t index, uint8_t out[PL_MAX_MSG]);
size_t pl_encode_light(uint8_t instance, uint8_t level, bool on, uint8_t out[4]);
size_t pl_encode_tank(const uint8_t data[8], uint8_t out[9]);
size_t pl_encode_dgn(uint8_t dgn_low, const uint8_t data[8], uint8_t out[10]);
size_t pl_encode_link(uint8_t flags, uint8_t major, uint8_t minor, int8_t dbm, uint8_t out[5]);

/* ------------------------------------------------------------ command -- */

typedef enum {
    PL_CMD_DIMMER = 0x21,      /* instance, action, level */
    PL_CMD_SWEEP  = 0x22,      /* 1 on, 0 off: the inside lights, one every 100 ms */
    PL_CMD_HVAC   = 0x23,      /* the 0FFCA 8 bytes */
    PL_CMD_TIME   = 0x24,      /* unix time u32, UTC offset in minutes i16 */
    PL_CMD_POWER  = 0x25,      /* dBm: 3 6 9 12 15 18 20 */
    PL_CMD_SYNC   = 0x26,      /* no argument: "subscribed and listening" -- the hub sends the
                                * catalog and everything it holds, then changes. Sent after every
                                * sign-in; the hub streams nothing before it (#154: an OS may keep
                                * a subscription from an earlier app run and not write it again). */
} pl_cmd_type_t;

typedef enum {
    PL_DIM_SET  = 0,
    PL_DIM_ON   = 1,
    PL_DIM_OFF  = 2,
    PL_DIM_UP   = 3,           /* ramp while held */
    PL_DIM_DOWN = 4,
    PL_DIM_STOP = 5,
} pl_dim_action_t;

typedef struct {
    uint8_t type;              /* pl_cmd_type_t */
    union {
        struct { uint8_t instance, action, level; } dimmer;
        bool    sweep_on;
        uint8_t hvac[8];
        struct { uint32_t unix_s; int16_t utc_offset_min; } time;
        int8_t  dbm;
    } u;
} pl_command_t;

bool pl_decode_command(const uint8_t *msg, size_t len, pl_command_t *c);
/* The app's side (and the laptop test tool's). */
size_t pl_encode_dimmer(uint8_t instance, uint8_t action, uint8_t level, uint8_t out[4]);
size_t pl_encode_time(uint32_t unix_s, int16_t utc_offset_min, uint8_t out[7]);

#ifdef __cplusplus
}
#endif
