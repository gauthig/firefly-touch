/*
 * hub_web -- the upload page on the hub's update network (#140).
 *
 *   GET  /        a status page for a browser
 *   GET  /status  the same as JSON, for tools/remote_flash.py
 *   POST /update  body = 64-byte signed manifest + the image
 *
 * Nothing is accepted unless its manifest verifies under the network key and
 * the image matches the manifest's SHA-256: the WPA2 password only gets a
 * laptop onto the network, the key is what authorises an install. The device
 * checks both again itself before switching to the new image.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"

#include "espnow_auth_hmac.h"
#include "fw_update.h"
#include "hub.h"

static const char *TAG = "hub_web";

#define MAX_IMAGE   0x400000u    /* one app slot */
#define ESP_APP_MAGIC 0xE9u

static esp_err_t send_err(httpd_req_t *req, const char *status, const char *msg)
{
    ESP_LOGW(TAG, "upload refused: %s", msg);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, msg);
}

/* Reads exactly len bytes, or fails. */
static bool recv_all(httpd_req_t *req, uint8_t *buf, size_t len, espnow_sha256_t *sha)
{
    size_t got = 0;
    int timeouts = 0;
    while (got < len) {
        const size_t want = len - got > 8192u ? 8192u : len - got;
        const int n = httpd_req_recv(req, (char *)&buf[got], want);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        if (sha != NULL) {
            espnow_sha256_update(sha, &buf[got], (size_t)n);
        }
        got += (size_t)n;
        timeouts = 0;
    }
    return true;
}

static esp_err_t update_post(httpd_req_t *req)
{
    const uint8_t *key = hub_key();
    if (key == NULL) {
        return send_err(req, "403 Forbidden", "the hub has no real network key; nothing can be installed");
    }
    if (hub_send_busy()) {
        return send_err(req, "409 Conflict", "an update is already running; wait for it to finish");
    }
    const size_t total = req->content_len;
    if (total <= FW_MANIFEST_LEN || total > FW_MANIFEST_LEN + MAX_IMAGE) {
        return send_err(req, "400 Bad Request", "body must be a 64-byte manifest followed by the image");
    }
    uint8_t raw[FW_MANIFEST_LEN];
    fw_manifest_t m;
    if (!recv_all(req, raw, sizeof(raw), NULL)) {
        return send_err(req, "400 Bad Request", "upload cut short");
    }
    if (!fw_manifest_open(key, raw, sizeof(raw), &m)) {
        return send_err(req, "403 Forbidden", "manifest signature does not verify: wrong network key?");
    }
    if (m.size != total - FW_MANIFEST_LEN || m.role == FW_ROLE_NONE || m.role > FW_ROLE_HUB) {
        return send_err(req, "400 Bad Request", "manifest does not describe this upload");
    }
    if (m.role == FW_ROLE_HUB) {
        const fw_check_t c = hub_self_check(&m);
        if (c != FW_CHECK_OK) {
            return send_err(req, "409 Conflict", c == FW_CHECK_DOWNGRADE ? "not newer than the hub's own version"
                                               : c == FW_CHECK_REPLAY    ? "older than the hub's last install"
                                                                         : "not installable on the hub");
        }
    }

    uint8_t *img = heap_caps_malloc(m.size, MALLOC_CAP_SPIRAM);
    if (img == NULL) {
        return send_err(req, "500 Internal Server Error", "no room for the image");
    }
    hub_window_upload(true);
    espnow_sha256_t sha;
    espnow_sha256_init(&sha);
    const bool ok = recv_all(req, img, m.size, &sha);
    uint8_t got[ESPNOW_SHA256_LEN];
    espnow_sha256_final(&sha, got);
    const char *why = !ok                                          ? "upload cut short"
                    : memcmp(got, m.sha256, sizeof(got)) != 0      ? "image does not match its manifest"
                    : img[0] != ESP_APP_MAGIC                      ? "not an ESP32 application image"
                                                                   : NULL;
    if (why != NULL) {
        heap_caps_free(img);
        hub_window_upload(false);
        return send_err(req, "400 Bad Request", why);
    }

    char msg[96];
    if (m.role == FW_ROLE_HUB) {
        if (hub_self_install(&m, img) != ESP_OK) {
            heap_caps_free(img);
            hub_window_upload(false);
            return send_err(req, "500 Internal Server Error", "could not write the hub's spare slot");
        }
        /* img stays allocated: the hub restarts in a second. */
        snprintf(msg, sizeof(msg), "hub v%u.%02u installed; restarting\n", m.ver_major, m.ver_minor);
        httpd_resp_set_type(req, "text/plain");
        return httpd_resp_sendstr(req, msg);
    }
    if (!hub_send_begin(raw, &m, img)) {
        heap_caps_free(img);
        hub_window_upload(false);
        return send_err(req, "409 Conflict", "an update is already running; wait for it to finish");
    }
    snprintf(msg, sizeof(msg), "accepted: sending v%u.%02u to %s\n", m.ver_major, m.ver_minor,
             hub_role_name(m.role));
    httpd_resp_set_status(req, "202 Accepted");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, msg);
}

static esp_err_t status_get(httpd_req_t *req)
{
    char json[384];
    hub_send_status_json(json, sizeof(json));
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t root_get(httpd_req_t *req)
{
    char json[384];
    hub_send_status_json(json, sizeof(json));
    char page[768];
    snprintf(page, sizeof(page),
             "<!DOCTYPE html><html><head><meta charset=utf-8><meta http-equiv=refresh content=3>"
             "<title>firefly hub</title></head><body style=\"font-family:sans-serif\">"
             "<h2>firefly services hub v%u.%02u</h2>"
             "<p>Update network: %" PRIu32 " min left.</p>"
             "<p>Last update: <code>%s</code></p>"
             "<p>Send updates with <code>python tools/remote_flash.py &lt;device&gt;</code>.</p>"
             "</body></html>",
             HUB_FW_MAJOR, HUB_FW_MINOR, hub_window_minutes_left(), json);
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_sendstr(req, page);
}

esp_err_t hub_web_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 6144;
    cfg.recv_wait_timeout = 10;
    cfg.lru_purge_enable = true;
    httpd_handle_t srv = NULL;
    esp_err_t err = httpd_start(&srv, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "web server failed: %s", esp_err_to_name(err));
        return err;
    }
    const httpd_uri_t uris[] = {
        { .uri = "/",       .method = HTTP_GET,  .handler = root_get },
        { .uri = "/status", .method = HTTP_GET,  .handler = status_get },
        { .uri = "/update", .method = HTTP_POST, .handler = update_post },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
    return ESP_OK;
}
