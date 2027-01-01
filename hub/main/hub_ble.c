/*
 * hub_ble -- the services hub's Bluetooth LE side for the phone app (#142, NimBLE).
 *
 * Stage 2 (#154), docs/SPEC-phone-app.md §5:
 *  - Pairing only inside the window main_cabinet opens (ADD on the SERVICES HUB
 *    card, ESP-NOW PAIR_CMD) or the USB command "ble pair": 2 minutes, one
 *    device. LE Secure Connections with a 6-digit passkey; the hub has no screen,
 *    so the code goes to main_cabinet in PAIR_STATE, encrypted with the network
 *    key. Outside the window a pairing attempt ends the connection.
 *  - Up to CONFIG_BT_NIMBLE_MAX_BONDS bonds; when full, ADD says so and nothing
 *    is overwritten. FORGET ALL erases every bond.
 *  - Every characteristic but the version needs an authenticated, encrypted link.
 *    The app then proves itself with its secret (components/phone_link): no
 *    commands and no status until it has.
 *  - Status: the light catalog, then everything held, then changes as they are
 *    heard on the bus (hub_can's listener). Commands: lights, the inside-lights
 *    sweep, the thermostat (0FFCA), Bluetooth power, time.
 *
 * Transmit power is the owner's to change at will (2027-01-01): stored in NVS,
 * from the app's POWER command or the USB command "ble power <dBm>", applied at
 * once. Kconfig FIREFLY_HUB_BLE_TX_POWER is only the starting value, +9 dBm.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_bt.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"

#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "os/os_mbuf.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "espnow_link.h"
#include "firefly_dgn.h"
#include "fw_update.h"
#include "phone_link.h"
#include "rvc_protocol.h"

#include "hub.h"
#include "hub_can.h"

static const char *TAG = "hub_ble";

void ble_store_config_init(void);

#define BLE_NAME         "firefly-hub"
#define MAX_CONN         CONFIG_BT_NIMBLE_MAX_CONNECTIONS
#define MAX_BONDS        CONFIG_BT_NIMBLE_MAX_BONDS
#define PAIR_WINDOW_MS   (120u * 1000u)
#define RESULT_HOLD_MS   (30u * 1000u)    /* PAIRED / FAILED / ... shown this long */
#define UNENC_LIMIT_MS   (30u * 1000u)    /* a connection that never secures is dropped (not one pairing) */
#define DROP_DELAY_MS    300u             /* lets a last RESULT reach the app */
#define LINK_EVERY_MS    5000u
#define TICK_MS          20u
#define SWEEP_STEP_MS    100u
#define OUT_QUEUE_LEN    96u
#define SEND_PER_TICK    2        /* at most 100 status messages a second... */
#define MBUF_RESERVE     6        /* ...and never the last buffers: an incoming write needs one (#154) */
#define ALL_CONNS        0xFFFFu

/* The level the hub starts at when none is stored (Kconfig FIREFLY_HUB_BLE_TX_POWER). */
#if CONFIG_FIREFLY_HUB_BLE_TX_3DBM
#define TX_DBM_DEFAULT 3
#elif CONFIG_FIREFLY_HUB_BLE_TX_6DBM
#define TX_DBM_DEFAULT 6
#elif CONFIG_FIREFLY_HUB_BLE_TX_12DBM
#define TX_DBM_DEFAULT 12
#elif CONFIG_FIREFLY_HUB_BLE_TX_15DBM
#define TX_DBM_DEFAULT 15
#elif CONFIG_FIREFLY_HUB_BLE_TX_18DBM
#define TX_DBM_DEFAULT 18
#elif CONFIG_FIREFLY_HUB_BLE_TX_20DBM
#define TX_DBM_DEFAULT 20
#else
#define TX_DBM_DEFAULT 9
#endif

#define NVS_NS      "hub"
#define NVS_BLE_DBM "ble_dbm"
#define NVS_BONDS   "hub_bond"    /* one pl_bond_t per bonded device, keyed by address */

/* The levels the S3 sends at, in dBm. */
static const struct {
    int8_t            dbm;
    esp_power_level_t level;
} k_levels[] = {
    { 3, ESP_PWR_LVL_P3 },   { 6, ESP_PWR_LVL_P6 },   { 9, ESP_PWR_LVL_P9 },  { 12, ESP_PWR_LVL_P12 },
    { 15, ESP_PWR_LVL_P15 }, { 18, ESP_PWR_LVL_P18 }, { 20, ESP_PWR_LVL_P20 },
};

/* a6fda8e7-82bf-4256-a7e8-2ed806b9aa66 and neighbours: ...67 version, ...68
 * session, ...69 command, ...6a status. */
#define FF_UUID(last) BLE_UUID128_INIT(last, 0xaa, 0xb9, 0x06, 0xd8, 0x2e, 0xe8, 0xa7, 0x56, 0x42, \
                                       0xbf, 0x82, 0xe7, 0xa8, 0xfd, 0xa6)
static const ble_uuid128_t k_svc_uuid = FF_UUID(0x66);
static const ble_uuid128_t k_info_uuid = FF_UUID(0x67);
static const ble_uuid128_t k_session_uuid = FF_UUID(0x68);
static const ble_uuid128_t k_command_uuid = FF_UUID(0x69);
static const ble_uuid128_t k_status_uuid = FF_UUID(0x6a);

typedef struct {
    bool         used;
    uint16_t     handle;
    uint32_t     since_ms;
    bool         secure;         /* encrypted and authenticated (passkey) */
    ble_addr_t   id_addr;
    pl_session_t ses;
    bool         status_sub;
    bool         synced;         /* the app said SYNC since its last HELLO */
    bool         want_snapshot;
    uint32_t     drop_at_ms;     /* 0 = not dropping */
    int8_t       rssi;
} conn_t;

typedef struct {
    uint16_t conn;               /* a handle, or ALL_CONNS: every signed-in phone */
    uint8_t  len;
    uint8_t  data[PL_MAX_MSG];
} out_t;

typedef struct {
    ble_addr_t addr;
    uint32_t   ms;
    bool       used;
} fresh_t;

static uint8_t           s_addr_type;
static volatile bool     s_up;
static volatile int8_t   s_dbm = TX_DBM_DEFAULT;
static volatile uint32_t s_connects;
static uint16_t          s_session_val;
static uint16_t          s_status_val;
static SemaphoreHandle_t s_mx;            /* recursive: NimBLE calls back inside our calls */
static QueueHandle_t     s_out;
static conn_t            s_conns[MAX_CONN];
static fresh_t           s_fresh[MAX_BONDS];
static volatile uint32_t s_out_dropped;
static volatile uint32_t s_sent;

/* Pairing window (all under s_mx). */
static uint8_t  s_pair = FW_PAIR_IDLE;
static uint32_t s_pair_until;     /* window deadline, or when a result stops being shown */
static uint16_t s_pair_req;       /* last PAIR_CMD id handled */
static uint16_t s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
static uint32_t s_nonce;
static uint32_t s_code;
static bool     s_pair_usb;       /* opened from USB: the code goes to the log too */
static bool     s_state_now;      /* send PAIR_STATE at the next tick */

/* Sweep (the inside lights, one every 100 ms). */
static volatile bool s_sweep;
static volatile bool s_sweep_on;

static void advertise(void);

static void lock(void)
{
    xSemaphoreTakeRecursive(s_mx, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGiveRecursive(s_mx);
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static conn_t *conn_find(uint16_t h)
{
    for (unsigned i = 0; i < MAX_CONN; i++) {
        if (s_conns[i].used && s_conns[i].handle == h) {
            return &s_conns[i];
        }
    }
    return NULL;
}

static int bond_count(void)
{
    int n = 0;
    if (ble_store_util_count(BLE_STORE_OBJ_TYPE_PEER_SEC, &n) != 0) {
        return 0;
    }
    return n;
}

/* ----------------------------------------------------------- bonds (NVS) -- */

static void bond_key(const ble_addr_t *a, char key[16])
{
    snprintf(key, 16, "%02x%02x%02x%02x%02x%02x%u", a->val[5], a->val[4], a->val[3], a->val[2],
             a->val[1], a->val[0], a->type);
}

static void bond_load(const ble_addr_t *a, pl_bond_t *b)
{
    memset(b, 0, sizeof(*b));
    char key[16];
    bond_key(a, key);
    nvs_handle_t h;
    if (nvs_open(NVS_BONDS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t len = sizeof(*b);
    if (nvs_get_blob(h, key, b, &len) != ESP_OK || len != sizeof(*b)) {
        memset(b, 0, sizeof(*b));
    }
    nvs_close(h);
}

static void bond_save(const ble_addr_t *a, const pl_bond_t *b)
{
    char key[16];
    bond_key(a, key);
    nvs_handle_t h;
    if (nvs_open(NVS_BONDS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "bond not saved: NVS");
        return;
    }
    nvs_set_blob(h, key, b, sizeof(*b));
    nvs_commit(h);
    nvs_close(h);
}

static void bond_erase_all(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_BONDS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void bond_erase(const ble_addr_t *a)
{
    char key[16];
    bond_key(a, key);
    nvs_handle_t h;
    if (nvs_open(NVS_BONDS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_key(h, key);
        nvs_commit(h);
        nvs_close(h);
    }
}

static bool fresh_find(const ble_addr_t *a, uint32_t *ms)
{
    for (unsigned i = 0; i < MAX_BONDS; i++) {
        if (s_fresh[i].used && ble_addr_cmp(&s_fresh[i].addr, a) == 0) {
            *ms = s_fresh[i].ms;
            return true;
        }
    }
    return false;
}

static void fresh_add(const ble_addr_t *a, uint32_t ms)
{
    unsigned slot = 0;
    for (unsigned i = 0; i < MAX_BONDS; i++) {
        if (!s_fresh[i].used || ble_addr_cmp(&s_fresh[i].addr, a) == 0) {
            slot = i;
            break;
        }
        if (s_fresh[i].ms < s_fresh[slot].ms) {
            slot = i;   /* otherwise the oldest */
        }
    }
    s_fresh[slot] = (fresh_t){ .addr = *a, .ms = ms, .used = true };
}

/* ---------------------------------------------------------------- sending -- */

static void queue_out(uint16_t conn, const uint8_t *msg, size_t len)
{
    if (len == 0u || len > PL_MAX_MSG) {
        return;
    }
    out_t o = { .conn = conn, .len = (uint8_t)len };
    memcpy(o.data, msg, len);
    if (xQueueSend(s_out, &o, 0) != pdTRUE) {
        s_out_dropped++;
    }
}

static void indicate(uint16_t conn, const uint8_t *msg, size_t len)
{
    struct os_mbuf *om = ble_hs_mbuf_from_flat(msg, (uint16_t)len);
    if (om == NULL || ble_gatts_indicate_custom(conn, s_session_val, om) != 0) {
        ESP_LOGW(TAG, "session message to %u not sent", conn);
    }
}

static bool notify(uint16_t conn, const uint8_t *msg, size_t len)
{
    struct os_mbuf *om = ble_hs_mbuf_from_flat(msg, (uint16_t)len);
    return om != NULL && ble_gatts_notify_custom(conn, s_status_val, om) == 0;
}

/* One bus reading as a status message. Commands seen on the bus are not readings. */
static size_t can_msg(hub_can_kind_t kind, uint8_t key, const uint8_t data[8], uint8_t m[PL_MAX_MSG])
{
    if (kind == HUB_CAN_LIGHT) {
        return pl_encode_light(key, data[0], data[1] != 0u, m);
    }
    if (kind == HUB_CAN_TANK) {
        return pl_encode_tank(data, m);
    }
    if (key == (uint8_t)(FDGN_HVAC_CMD & 0xFFu) || key == (uint8_t)(FDGN_VALVE_CMD & 0xFFu)) {
        return 0u;
    }
    return pl_encode_dgn(key, data, m);
}

/* What the bus brings, for every signed-in phone. Runs in hub_can's RX task. */
static void on_can(hub_can_kind_t kind, uint8_t key, const uint8_t data[8])
{
    uint8_t m[PL_MAX_MSG];
    queue_out(ALL_CONNS, m, can_msg(kind, key, data, m));
}

/* The snapshot for one connection (hub_can_snapshot has no context argument,
 * and runs under s_mx, so this file-static is safe). */
static uint16_t s_snap_conn;
static void on_snap(hub_can_kind_t kind, uint8_t key, const uint8_t data[8])
{
    uint8_t m[PL_MAX_MSG];
    queue_out(s_snap_conn, m, can_msg(kind, key, data, m));
}

static size_t link_msg(uint8_t m[5])
{
    uint8_t f = 0;
    if (hub_can_g6_alive()) {
        f |= PL_LINK_G6;
    }
    if (hub_can_gateway_alive()) {
        f |= PL_LINK_GATEWAY;
    }
    if (hub_window_minutes_left() > 0u) {
        f |= PL_LINK_UPDATES;
    }
    return pl_encode_link(f, HUB_FW_MAJOR, HUB_FW_MINOR, s_dbm, m);
}

static void snapshot(uint16_t conn)
{
    uint8_t m[PL_MAX_MSG];
    for (uint8_t i = 0; i < pl_catalog_count(); i++) {
        queue_out(conn, m, pl_encode_catalog(i, m));
    }
    queue_out(conn, m, link_msg(m));
    s_snap_conn = conn;
    hub_can_snapshot(on_snap);
}

/* ------------------------------------------------------------ pairing -- */

static void pair_set(uint8_t state, uint32_t until)
{
    s_pair = state;
    s_pair_until = until;
    s_state_now = true;
}

static bool window_open(void)
{
    return (s_pair == FW_PAIR_WAITING || s_pair == FW_PAIR_CODE) &&
           s_pair_until - now_ms() <= PAIR_WINDOW_MS;
}

static void pair_state_send(void)
{
    fw_pair_state_t st = {
        .state = s_pair,
        .max = MAX_BONDS,
        .req = s_pair_req,
        .nonce = s_nonce,
    };
    const int n = bond_count();
    st.count = (uint8_t)(n > MAX_BONDS ? MAX_BONDS : n);
    if (window_open()) {
        st.secs_left = (uint8_t)((s_pair_until - now_ms() + 999u) / 1000u);
    }
    const uint8_t *key = hub_key();
    if (s_pair == FW_PAIR_CODE && key != NULL) {
        uint8_t ckey[FW_CRYPT_KEY_LEN];
        fw_crypt_key(key, ckey);
        st.code_enc = fw_pair_code_crypt(ckey, s_nonce, s_code);
    }
    uint8_t b[FW_PAIR_STATE_LEN];
    espnow_link_send_fw(ESPNOW_FW_FRAME_PAIR_STATE, b, fw_wire_pair_state(&st, b));
}

static void forget_all(void)
{
    for (unsigned i = 0; i < MAX_CONN; i++) {
        if (s_conns[i].used) {
            ble_gap_terminate(s_conns[i].handle, BLE_ERR_REM_USER_CONN_TERM);
        }
    }
    ble_store_clear();
    bond_erase_all();
    memset(s_fresh, 0, sizeof(s_fresh));
    s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
    pair_set(FW_PAIR_IDLE, 0);
    ESP_LOGW(TAG, "every phone and laptop forgotten");
}

static void pair_open(bool usb)
{
    if (bond_count() >= MAX_BONDS) {
        pair_set(FW_PAIR_FULL, now_ms() + RESULT_HOLD_MS);
        ESP_LOGW(TAG, "pairing refused: all %d slots taken (FORGET ALL first)", MAX_BONDS);
        return;
    }
    s_nonce = esp_random();
    s_code = 0;
    s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
    s_pair_usb = usb;
    pair_set(FW_PAIR_WAITING, now_ms() + PAIR_WINDOW_MS);
    ESP_LOGW(TAG, "pairing window open for %u s (%s)", (unsigned)(PAIR_WINDOW_MS / 1000u),
             usb ? "USB" : "main_cabinet");
}

static void pair_cancel(void)
{
    if (s_pair_conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(s_pair_conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
    pair_set(FW_PAIR_IDLE, 0);
    ESP_LOGW(TAG, "pairing window closed");
}

/* -------------------------------------------------------------- service -- */

static int info_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn;
    (void)attr;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    char buf[64];
    const int n = snprintf(buf, sizeof(buf), "firefly hub v%u.%02u, up %" PRIu32 " s",
                           HUB_FW_MAJOR, HUB_FW_MINOR,
                           (uint32_t)(esp_timer_get_time() / 1000000));
    return os_mbuf_append(ctxt->om, buf, (uint16_t)n) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int read_write(struct ble_gatt_access_ctxt *ctxt, uint8_t *buf, size_t cap, size_t *len)
{
    const uint16_t n = OS_MBUF_PKTLEN(ctxt->om);
    if (n == 0u || n > cap) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    uint16_t got = 0;
    if (ble_hs_mbuf_to_flat(ctxt->om, buf, (uint16_t)cap, &got) != 0) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    *len = got;
    return 0;
}

static int session_access(uint16_t h, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)attr;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    uint8_t msg[1u + PL_SECRET_LEN];
    size_t len = 0;
    const int rc = read_write(ctxt, msg, sizeof(msg), &len);
    if (rc != 0) {
        return rc;
    }
    lock();
    conn_t *c = conn_find(h);
    if (c == NULL || !c->secure) {
        unlock();
        return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
    }
    if (msg[0] == PL_SES_HELLO) {
        /* A new app start, perhaps on a link the OS kept open: stream nothing
         * until this run says SYNC, or the first messages reach no one. */
        c->synced = false;
        c->want_snapshot = false;
    }
    uint8_t result = PL_RES_REFUSED;
    const bool was_authed = pl_session_may_command(&c->ses);
    const pl_step_t step = pl_session_write(&c->ses, msg, len, now_ms(), &result);
    uint8_t out[1u + PL_CHALLENGE_LEN];
    switch (step) {
    case PL_STEP_SAVE_AND_RESULT:
        bond_save(&c->id_addr, &c->ses.bond);
        indicate(h, out, pl_encode_result(result, out));
        break;
    case PL_STEP_SAVE_AND_CHALLENGE:
        bond_save(&c->id_addr, &c->ses.bond);
        ESP_LOGW(TAG, "connection %u: app secret set", h);
        /* fall through */
    case PL_STEP_CHALLENGE: {
        uint8_t rnd[PL_CHALLENGE_LEN];
        esp_fill_random(rnd, sizeof(rnd));
        indicate(h, out, pl_session_challenge(&c->ses, rnd, out));
        break;
    }
    case PL_STEP_RESULT:
        indicate(h, out, pl_encode_result(result, out));
        break;
    case PL_STEP_RESULT_THEN_DROP:
        indicate(h, out, pl_encode_result(result, out));
        c->drop_at_ms = now_ms() + DROP_DELAY_MS;
        if (c->drop_at_ms == 0u) {
            c->drop_at_ms = 1u;
        }
        ESP_LOGW(TAG, "connection %u refused (result %u)", h, result);
        break;
    default:
        break;
    }
    if (!was_authed && pl_session_may_command(&c->ses)) {
        c->want_snapshot = true;
        ESP_LOGW(TAG, "connection %u: phone signed in", h);
    } else if (step != PL_STEP_RESULT_THEN_DROP && result == PL_RES_LAPTOP_OK) {
        ESP_LOGW(TAG, "connection %u: laptop signed in (updates only)", h);
    }
    unlock();
    return 0;
}

static void do_dimmer(const pl_command_t *cmd)
{
    static const rvc_dimmer_cmd_t k_map[] = {
        [PL_DIM_SET] = RVC_DIMMER_CMD_SET_LEVEL,  [PL_DIM_ON] = RVC_DIMMER_CMD_ON_DELAY,
        [PL_DIM_OFF] = RVC_DIMMER_CMD_OFF,        [PL_DIM_UP] = RVC_DIMMER_CMD_RAMP_UP,
        [PL_DIM_DOWN] = RVC_DIMMER_CMD_RAMP_DOWN, [PL_DIM_STOP] = RVC_DIMMER_CMD_STOP,
    };
    const uint8_t a = cmd->u.dimmer.action;
    const uint8_t inst = cmd->u.dimmer.instance;
    /* The panels' frames: ON/OFF at 100 %, ramps and stop with no level, SET as asked. */
    uint8_t level = RVC_FIELD_NA;
    if (a == PL_DIM_ON || a == PL_DIM_OFF) {
        level = RVC_LEVEL_MAX;
    } else if (a == PL_DIM_SET) {
        level = cmd->u.dimmer.level;
    }
    /* A light with two instances is driven as one (#93): both, always. */
    for (uint8_t i = 0; i < pl_catalog_count(); i++) {
        const pl_light_t *l = pl_catalog_get(i);
        if (l->inst[0] == inst || (l->inst[1] != 0u && l->inst[1] == inst)) {
            hub_can_send_dimmer(l->inst[0], k_map[a], level);
            if (l->inst[1] != 0u) {
                hub_can_send_dimmer(l->inst[1], k_map[a], level);
            }
            return;
        }
    }
    ESP_LOGW(TAG, "light %u is not a coach light: ignored", inst);
}

static int command_access(uint16_t h, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)attr;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    uint8_t msg[16];
    size_t len = 0;
    const int rc = read_write(ctxt, msg, sizeof(msg), &len);
    if (rc != 0) {
        return rc;
    }
    lock();
    const conn_t *c = conn_find(h);
    const bool may = c != NULL && c->secure && pl_session_may_command(&c->ses);
    unlock();
    if (!may) {
        return BLE_ATT_ERR_INSUFFICIENT_AUTHOR;
    }
    pl_command_t cmd;
    if (!pl_decode_command(msg, len, &cmd)) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    switch (cmd.type) {
    case PL_CMD_DIMMER:
        do_dimmer(&cmd);
        break;
    case PL_CMD_SYNC:
        lock();
        if (conn_find(h) != NULL) {
            conn_find(h)->synced = true;
            conn_find(h)->want_snapshot = true;
        }
        unlock();
        break;
    case PL_CMD_SWEEP:
        s_sweep_on = cmd.u.sweep_on;
        s_sweep = true;
        break;
    case PL_CMD_HVAC: {
        fdgn_hvac_cmd_t hv;
        if (!fdgn_decode_hvac_cmd(cmd.u.hvac, 8, &hv)) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        hub_can_send_dgn(FDGN_HVAC_CMD, cmd.u.hvac);
        break;
    }
    case PL_CMD_TIME:
        ESP_LOGI(TAG, "phone time %" PRIu32 " (UTC%+d min)", cmd.u.time.unix_s,
                 cmd.u.time.utc_offset_min);
        break;
    case PL_CMD_POWER:
        hub_ble_set_power(cmd.u.dbm);
        break;
    default:
        return BLE_ATT_ERR_UNLIKELY;
    }
    return 0;
}

static int status_access(uint16_t h, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)h;
    (void)attr;
    (void)ctxt;
    (void)arg;
    return BLE_ATT_ERR_READ_NOT_PERMITTED;   /* notify only */
}

#define SECURE_W (BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN)

static const struct ble_gatt_svc_def k_services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &k_svc_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            { .uuid = &k_info_uuid.u, .access_cb = info_access, .flags = BLE_GATT_CHR_F_READ },
            { .uuid = &k_session_uuid.u, .access_cb = session_access,
              .flags = SECURE_W | BLE_GATT_CHR_F_INDICATE, .val_handle = &s_session_val },
            { .uuid = &k_command_uuid.u, .access_cb = command_access, .flags = SECURE_W },
            { .uuid = &k_status_uuid.u, .access_cb = status_access,
              .flags = BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_status_val },
            { 0 },
        },
    },
    { 0 },
};

/* ----------------------------------------------------------- connection -- */

static void set_conn_power(uint16_t conn);

static void on_encrypted(uint16_t h, int status)
{
    struct ble_gap_conn_desc d;
    conn_t *c = conn_find(h);
    if (c == NULL || ble_gap_conn_find(h, &d) != 0) {
        return;
    }
    const bool pairing_this = s_pair == FW_PAIR_CODE && s_pair_conn == h;
    if (status != 0 || !d.sec_state.encrypted || !d.sec_state.authenticated) {
        ESP_LOGW(TAG, "connection %u: not secured (%d)", h, status);
        if (pairing_this) {
            s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
            pair_set(FW_PAIR_FAILED, now_ms() + RESULT_HOLD_MS);
        }
        ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
        return;
    }
    c->secure = true;
    c->id_addr = d.peer_id_addr;
    if (pairing_this) {
        fresh_add(&d.peer_id_addr, now_ms());
        bond_erase(&d.peer_id_addr);     /* a stale record must not carry over */
        s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
        pair_set(FW_PAIR_PAIRED, now_ms() + RESULT_HOLD_MS);
        ESP_LOGW(TAG, "connection %u paired (%d of %d)", h, bond_count(), MAX_BONDS);
    }
    pl_bond_t b;
    bond_load(&d.peer_id_addr, &b);
    uint32_t paired_ms = 0;
    const bool fresh = fresh_find(&d.peer_id_addr, &paired_ms);
    pl_session_begin(&c->ses, &b, fresh, paired_ms);
}

static int gap_event(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    lock();
    int ret = 0;
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status == 0) {
            conn_t *slot = NULL;
            for (unsigned i = 0; i < MAX_CONN && slot == NULL; i++) {
                if (!s_conns[i].used) {
                    slot = &s_conns[i];
                }
            }
            if (slot != NULL) {
                *slot = (conn_t){ .used = true, .handle = ev->connect.conn_handle,
                                  .since_ms = now_ms() };
                s_connects++;
                set_conn_power(ev->connect.conn_handle);
                ESP_LOGI(TAG, "connection %u", ev->connect.conn_handle);
            } else {
                ble_gap_terminate(ev->connect.conn_handle, BLE_ERR_CONN_LIMIT);
            }
        }
        advertise();   /* keep advertising while slots remain */
        break;
    case BLE_GAP_EVENT_DISCONNECT: {
        const uint16_t h = ev->disconnect.conn.conn_handle;
        conn_t *c = conn_find(h);
        if (c != NULL) {
            ESP_LOGI(TAG, "connection %u closed (reason 0x%03x), last signal %d dBm", h,
                     ev->disconnect.reason, c->rssi);
            memset(c, 0, sizeof(*c));
        }
        if (s_pair == FW_PAIR_CODE && s_pair_conn == h) {
            s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
            pair_set(FW_PAIR_FAILED, now_ms() + RESULT_HOLD_MS);
        }
        advertise();
        break;
    }
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        const uint16_t h = ev->passkey.conn_handle;
        if (ev->passkey.params.action != BLE_SM_IOACT_DISP || s_pair != FW_PAIR_WAITING ||
            !window_open()) {
            ESP_LOGW(TAG, "pairing refused on connection %u: window closed", h);
            ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
            break;
        }
        s_code = esp_random() % 1000000u;
        s_pair_conn = h;
        struct ble_sm_io io = { .action = BLE_SM_IOACT_DISP, .passkey = s_code };
        if (ble_sm_inject_io(h, &io) != 0) {
            ble_gap_terminate(h, BLE_ERR_AUTH_FAIL);
            break;
        }
        pair_set(FW_PAIR_CODE, s_pair_until);
        if (s_pair_usb) {
            ESP_LOGW(TAG, "pairing code %06" PRIu32 " (window opened from USB)", s_code);
        } else {
            ESP_LOGW(TAG, "pairing: code sent to main_cabinet");
        }
        break;
    }
    case BLE_GAP_EVENT_ENC_CHANGE:
        on_encrypted(ev->enc_change.conn_handle, ev->enc_change.status);
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        /* A bonded device lost its keys and pairs again: only inside the window. */
        struct ble_gap_conn_desc d;
        if (s_pair == FW_PAIR_WAITING && window_open() &&
            ble_gap_conn_find(ev->repeat_pairing.conn_handle, &d) == 0) {
            ble_store_util_delete_peer(&d.peer_id_addr);
            bond_erase(&d.peer_id_addr);
            ret = BLE_GAP_REPEAT_PAIRING_RETRY;
        } else {
            ret = BLE_GAP_REPEAT_PAIRING_IGNORE;
        }
        break;
    }
    case BLE_GAP_EVENT_SUBSCRIBE: {
        conn_t *c = conn_find(ev->subscribe.conn_handle);
        if (c != NULL && ev->subscribe.attr_handle == s_status_val) {
            c->status_sub = ev->subscribe.cur_notify;
        }
        break;
    }
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "connection %u: MTU %u", ev->mtu.conn_handle, ev->mtu.value);
        break;
    default:
        break;
    }
    unlock();
    return ret;
}

/* Never overwrite a bond: a full store refuses the pairing instead. */
static int store_status(struct ble_store_status_event *event, void *arg)
{
    (void)arg;
    if (event->event_code == BLE_STORE_EVENT_OVERFLOW || event->event_code == BLE_STORE_EVENT_FULL) {
        ESP_LOGW(TAG, "bond store full: pairing refused");
        return BLE_HS_ESTORE_CAP;
    }
    return 0;
}

static void advertise(void)
{
    int used = 0;
    for (unsigned i = 0; i < MAX_CONN; i++) {
        used += s_conns[i].used ? 1 : 0;
    }
    if (used >= MAX_CONN || ble_gap_adv_active()) {
        return;
    }
    struct ble_hs_adv_fields f = { 0 };
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    f.name = (const uint8_t *)BLE_NAME;
    f.name_len = sizeof(BLE_NAME) - 1u;
    f.name_is_complete = 1;
    f.tx_pwr_lvl_is_present = 1;
    f.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;
    int rc = ble_gap_adv_set_fields(&f);
    if (rc == 0) {
        /* The 128-bit UUID does not fit beside the name: it goes in the scan response. */
        struct ble_hs_adv_fields r = { 0 };
        r.uuids128 = (ble_uuid128_t *)&k_svc_uuid;
        r.num_uuids128 = 1;
        r.uuids128_is_complete = 1;
        rc = ble_gap_adv_rsp_set_fields(&r);
    }
    if (rc == 0) {
        const struct ble_gap_adv_params p = {
            .conn_mode = BLE_GAP_CONN_MODE_UND,
            .disc_mode = BLE_GAP_DISC_MODE_GEN,
        };
        rc = ble_gap_adv_start(s_addr_type, NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
    }
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "advertising failed (%d)", rc);
    }
}

/* --------------------------------------------------------------- power -- */

/* Sets the level for advertising, for connections still to come (DEFAULT), and
 * for every open connection. On the S3 a connection's own level exists only
 * while it is open, so the connect event applies it too (set_conn_power). */
static esp_power_level_t level_of(int8_t dbm, bool *found)
{
    for (size_t i = 0; i < sizeof(k_levels) / sizeof(k_levels[0]); i++) {
        if (k_levels[i].dbm == dbm) {
            *found = true;
            return k_levels[i].level;
        }
    }
    *found = false;
    return ESP_PWR_LVL_P9;
}

static void set_conn_power(uint16_t conn)
{
    bool found;
    const esp_power_level_t lvl = level_of(s_dbm, &found);
    if (conn != BLE_HS_CONN_HANDLE_NONE &&
        esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_CONN, conn, lvl) != ESP_OK) {
        ESP_LOGE(TAG, "connection %u did not take +%d dBm", conn, s_dbm);
    }
}

static bool apply_power(int8_t dbm)
{
    bool found;
    const esp_power_level_t lvl = level_of(dbm, &found);
    if (!found) {
        return false;
    }
    const bool ok = esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_DEFAULT, 0, lvl) == ESP_OK &&
                    esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_ADV, 0, lvl) == ESP_OK &&
                    esp_ble_tx_power_get_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_ADV, 0) == lvl;
    if (!ok) {
        ESP_LOGE(TAG, "the controller did not take +%d dBm", dbm);
        return false;
    }
    s_dbm = dbm;
    lock();
    for (unsigned i = 0; i < MAX_CONN; i++) {
        if (s_conns[i].used) {
            set_conn_power(s_conns[i].handle);
        }
    }
    unlock();
    return true;
}

/* ----------------------------------------------------------------- host -- */

static void on_sync(void)
{
    if (ble_hs_util_ensure_addr(0) != 0 || ble_hs_id_infer_auto(0, &s_addr_type) != 0) {
        ESP_LOGE(TAG, "no Bluetooth address");
        return;
    }
    int8_t dbm = TX_DBM_DEFAULT;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i8(h, NVS_BLE_DBM, &dbm);   /* left at the default if never stored */
        nvs_close(h);
    }
    if (!apply_power(dbm)) {
        apply_power(TX_DBM_DEFAULT);        /* a stored value this build doesn't know */
    }
    lock();
    advertise();
    unlock();
    s_up = true;
    ESP_LOGW(TAG, "advertising as \"%s\" at +%d dBm, %d of %d paired", BLE_NAME, s_dbm,
             bond_count(), MAX_BONDS);
}

static void on_reset(int reason)
{
    ESP_LOGE(TAG, "Bluetooth host reset (%d)", reason);
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();   /* returns only on nimble_port_stop() */
    nimble_port_freertos_deinit();
}

/* ---------------------------------------------------------- the ticker -- */

/* Sends queued status, runs the sweep and the pairing window, drops connections
 * that have been refused or never secured, and tells the panels about pairing. */
static void ble_task(void *arg)
{
    (void)arg;
    out_t o;
    bool have = false;
    unsigned tries = 0;   /* ticks the message in hand has waited for a buffer */
    uint32_t last_link = 0, last_state = 0, last_sweep = 0, last_rssi = 0;
    uint8_t sweep_i = 0, sweep_j = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
        const uint32_t now = now_ms();

        lock();
        for (unsigned i = 0; i < MAX_CONN; i++) {
            conn_t *c = &s_conns[i];
            if (!c->used) {
                continue;
            }
            if (c->want_snapshot && c->synced) {
                c->want_snapshot = false;
                snapshot(c->handle);
            }
            if (c->drop_at_ms != 0u && (int32_t)(now - c->drop_at_ms) >= 0) {
                c->drop_at_ms = 0;
                ble_gap_terminate(c->handle, BLE_ERR_REM_USER_CONN_TERM);
            } else if (!c->secure && c->handle != s_pair_conn && now - c->since_ms > UNENC_LIMIT_MS) {
                /* Not the connection typing the code: that one has the window's 2 minutes. */
                ESP_LOGW(TAG, "connection %u never secured: dropped", c->handle);
                ble_gap_terminate(c->handle, BLE_ERR_REM_USER_CONN_TERM);
                c->since_ms = now;   /* once */
            }
        }
        /* The pairing window, and the result shown after it. */
        if (s_pair != FW_PAIR_IDLE && (int32_t)(now - s_pair_until) >= 0) {
            if (s_pair == FW_PAIR_WAITING || s_pair == FW_PAIR_CODE) {
                if (s_pair_conn != BLE_HS_CONN_HANDLE_NONE) {
                    ble_gap_terminate(s_pair_conn, BLE_ERR_REM_USER_CONN_TERM);
                    s_pair_conn = BLE_HS_CONN_HANDLE_NONE;
                }
                pair_set(FW_PAIR_TIMED_OUT, now + RESULT_HOLD_MS);
                ESP_LOGW(TAG, "pairing window timed out");
            } else {
                pair_set(FW_PAIR_IDLE, 0);
            }
        }
        const uint32_t every = s_pair == FW_PAIR_IDLE ? 30000u : 1000u;
        if (s_state_now || now - last_state >= every) {
            s_state_now = false;
            last_state = now;
            pair_state_send();
        }
        if (now - last_link >= LINK_EVERY_MS) {
            last_link = now;
            uint8_t m[5];
            queue_out(ALL_CONNS, m, link_msg(m));
        }
        if (now - last_rssi >= 2000u) {
            last_rssi = now;
            for (unsigned i = 0; i < MAX_CONN; i++) {
                int8_t r;
                if (s_conns[i].used && ble_gap_conn_rssi(s_conns[i].handle, &r) == 0) {
                    s_conns[i].rssi = r;
                }
            }
        }
        /* Status out: a few per tick; one that did not fit waits for the next. */
        for (int k = 0; k < SEND_PER_TICK; k++) {
            if (os_msys_num_free() < MBUF_RESERVE) {
                break;   /* leave room for what the phone sends; the rest waits a tick */
            }
            if (!have && xQueueReceive(s_out, &o, 0) != pdTRUE) {
                break;
            }
            have = true;
            bool retry = false;
            for (unsigned i = 0; i < MAX_CONN; i++) {
                const conn_t *c = &s_conns[i];
                const bool target = o.conn == ALL_CONNS || c->handle == o.conn;
                if (c->used && target && c->synced && pl_session_may_command(&c->ses) &&
                    !c->want_snapshot) {
                    if (notify(c->handle, o.data, o.len)) {
                        s_sent++;
                    } else {
                        retry = true;   /* out of buffers: this one again next tick */
                    }
                }
            }
            if (retry && ++tries < 1000u / TICK_MS) {
                break;
            }
            if (retry) {
                s_out_dropped++;   /* a second without a buffer: let it go, don't hold up the rest */
            }
            tries = 0;
            have = false;
        }
        unlock();

        /* The inside lights, one every 100 ms, as the panels do (never a burst). */
        if (s_sweep && now - last_sweep >= SWEEP_STEP_MS) {
            last_sweep = now;
            while (sweep_i < pl_catalog_count()) {
                const pl_light_t *l = pl_catalog_get(sweep_i);
                if (!l->inside || sweep_j > 1u || l->inst[sweep_j] == 0u) {
                    sweep_i++;
                    sweep_j = 0;
                    continue;
                }
                hub_can_send_dimmer(l->inst[sweep_j],
                                    s_sweep_on ? RVC_DIMMER_CMD_ON_DELAY : RVC_DIMMER_CMD_OFF,
                                    RVC_LEVEL_MAX);
                sweep_j++;
                break;
            }
            if (sweep_i >= pl_catalog_count()) {
                s_sweep = false;
                sweep_i = 0;
                sweep_j = 0;
                ESP_LOGI(TAG, "inside lights %s: sweep done", s_sweep_on ? "ON" : "OFF");
            }
        }
    }
}

/* ------------------------------------------------------------------ API -- */

esp_err_t hub_ble_start(void)
{
    s_mx = xSemaphoreCreateRecursiveMutex();
    s_out = xQueueCreate(OUT_QUEUE_LEN, sizeof(out_t));
    if (s_mx == NULL || s_out == NULL) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NimBLE init failed (%s)", esp_err_to_name(err));
        return err;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.store_status_cb = store_status;
    /* LE Secure Connections only, passkey shown (on main_cabinet), bonded. */
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_sc_only = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

    ble_svc_gap_init();
    ble_svc_gatt_init();
    int rc = ble_gatts_count_cfg(k_services);
    if (rc == 0) {
        rc = ble_gatts_add_svcs(k_services);
    }
    if (rc == 0) {
        rc = ble_svc_gap_device_name_set(BLE_NAME);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "service setup failed (%d)", rc);
        return ESP_FAIL;
    }
    ble_store_config_init();
    hub_can_set_listener(on_can);
    nimble_port_freertos_init(host_task);
    xTaskCreate(ble_task, "hub_ble", 4096, NULL, 4, NULL);
    return ESP_OK;
}

void hub_ble_pair_cmd(const fw_pair_cmd_t *c)
{
    lock();
    if (c->req == s_pair_req && s_pair_req != 0u) {
        s_state_now = true;   /* a repeat: just say where things stand */
        unlock();
        return;
    }
    s_pair_req = c->req;
    switch (c->action) {
    case FW_PAIR_OPEN:
        pair_open(false);
        break;
    case FW_PAIR_CANCEL:
        pair_cancel();
        break;
    case FW_PAIR_FORGET:
        forget_all();
        break;
    default:
        break;
    }
    s_state_now = true;
    unlock();
}

void hub_ble_pair_usb(bool forget)
{
    lock();
    if (forget) {
        forget_all();
    } else {
        pair_open(true);
    }
    unlock();
}

bool hub_ble_set_power(int dbm)
{
    if (!s_up || dbm < 0 || dbm > 127 || !apply_power((int8_t)dbm)) {
        ESP_LOGW(TAG, "Bluetooth power +%d dBm refused (choices: 3 6 9 12 15 18 20)", dbm);
        return false;
    }
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i8(h, NVS_BLE_DBM, (int8_t)dbm);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGW(TAG, "Bluetooth power now +%d dBm (kept across restarts)", dbm);
    return true;
}

int hub_ble_power_dbm(void)
{
    return s_dbm;
}

bool hub_ble_up(void)
{
    return s_up;
}

void hub_ble_report(void)
{
    int conns = 0, secure = 0, phones = 0;
    lock();
    for (unsigned i = 0; i < MAX_CONN; i++) {
        const conn_t *c = &s_conns[i];
        if (c->used) {
            conns++;
            secure += c->secure ? 1 : 0;
            phones += pl_session_may_command(&c->ses) ? 1 : 0;
            ESP_LOGI(TAG, "  connection %u: %s%s, signal %d dBm", c->handle,
                     c->secure ? "secure" : "not secured",
                     pl_session_may_command(&c->ses) ? ", phone signed in" : "", c->rssi);
        }
    }
    const uint8_t pair = s_pair;
    unlock();
    ESP_LOGI(TAG, "Bluetooth: %s at +%d dBm | %d of %d paired | connections %d (secure %d,"
                  " phones %d) | pairing state %u | sent %" PRIu32 " dropped %" PRIu32,
             s_up ? "advertising" : "NOT UP", s_dbm, bond_count(), MAX_BONDS, conns, secure,
             phones, pair, s_sent, s_out_dropped);
}
