#include "web_server.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "input_dispatch.h"
#include "macro_engine.h"
#include "macro_program.h"
#include "mode_actions.h"
#include "session.h"
#include "usb_hid.h"

enum { MAX_WS_CLIENTS = 4, FRAME_MAX = AIRKEYS_SESSION_OVERHEAD + AIRKEYS_SESSION_MAX_PAYLOAD,
    HELLO_TYPE = 0x7f, CHALLENGE_TYPE = 0x80, AUTH_TYPE = 0x81, AUTH_OK_TYPE = 0x80,
    IDLE_TIMEOUT_US = 300000000 };
typedef enum { WS_WAIT_HELLO, WS_WAIT_AUTH, WS_AUTHENTICATED } ws_state_t;
typedef struct {
    airkeys_session_t session;
    airkeys_input_client_t input;
    uint8_t server_nonce[16];
    uint8_t client_nonce[16];
    int64_t last_activity;
    ws_state_t state;
    bool counted;
} ws_context_t;
static unsigned client_count;

static bool origin_allowed(httpd_req_t *req)
{
    char host[96], origin[112], expected[112];
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK ||
        httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) != ESP_OK) return false;
    int n = snprintf(expected, sizeof(expected), "http://%s", host);
    return n > 0 && (size_t)n < sizeof(expected) && strcmp(expected, origin) == 0;
}

static esp_err_t websocket_pre_handshake(httpd_req_t *req)
{
    return origin_allowed(req) ? ESP_OK : ESP_FAIL;
}

static void free_context(void *data)
{
    ws_context_t *ctx = data;
    if (!ctx) return;
    if (ctx->state == WS_AUTHENTICATED) airkeys_input_client_disconnect(&ctx->input);
    airkeys_session_close(&ctx->session);
    if (ctx->counted && client_count) client_count--;
    memset(ctx, 0, sizeof(*ctx));
    free(ctx);
}

static esp_err_t send_binary(httpd_req_t *req, uint8_t *data, size_t length)
{
    httpd_ws_frame_t frame = { .final = true, .fragmented = false, .type = HTTPD_WS_TYPE_BINARY,
        .payload = data, .len = length };
    return httpd_ws_send_frame(req, &frame);
}

static esp_err_t close_with_error(httpd_req_t *req, ws_context_t *ctx)
{
    if (ctx && req->sess_ctx == ctx) {
        req->sess_ctx = NULL;
        req->free_ctx = NULL;
        free_context(ctx);
    }
    httpd_ws_frame_t close_frame = { .final = true, .type = HTTPD_WS_TYPE_CLOSE, .payload = NULL, .len = 0 };
    httpd_ws_send_frame(req, &close_frame);
    return ESP_FAIL;
}

static esp_err_t websocket_handler(httpd_req_t *req)
{
    // The handshake carries no token. Origin is checked before upgrade; binary frames then run
    // the in-band nonce/proof exchange.
    ws_context_t *ctx = req->sess_ctx;
    if (!ctx) {
        if (client_count >= MAX_WS_CLIENTS) return close_with_error(req, NULL);
        ctx = calloc(1, sizeof(*ctx));
        if (!ctx) return ESP_ERR_NO_MEM;
        ctx->state = WS_WAIT_HELLO;
        ctx->last_activity = esp_timer_get_time();
        ctx->counted = true;
        client_count++;
        req->sess_ctx = ctx;
        req->free_ctx = free_context;
        int sockfd = httpd_req_to_sockfd(req);
        if (sockfd >= 0) {
            int nodelay = 1;
            (void)setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
        }
    }
    httpd_ws_frame_t packet = { .type = HTTPD_WS_TYPE_BINARY };
    esp_err_t err = httpd_ws_recv_frame(req, &packet, 0);
    if (err != ESP_OK || packet.type != HTTPD_WS_TYPE_BINARY || packet.len > FRAME_MAX)
        return close_with_error(req, ctx);
    uint8_t payload[FRAME_MAX];
    packet.payload = payload;
    err = httpd_ws_recv_frame(req, &packet, sizeof(payload));
    if (err != ESP_OK) return close_with_error(req, ctx);
    int64_t now = esp_timer_get_time();
    if (now - ctx->last_activity > IDLE_TIMEOUT_US) return close_with_error(req, ctx);
    ctx->last_activity = now;

    if (ctx->state == WS_WAIT_HELLO) {
        if (packet.len != 17 || payload[0] != HELLO_TYPE) return close_with_error(req, ctx);
        esp_fill_random(ctx->server_nonce, sizeof(ctx->server_nonce));
        memcpy(ctx->client_nonce, payload + 1, sizeof(ctx->client_nonce));
        uint8_t challenge[17] = { CHALLENGE_TYPE };
        memcpy(challenge + 1, ctx->server_nonce, sizeof(ctx->server_nonce));
        if (send_binary(req, challenge, sizeof(challenge)) != ESP_OK) return close_with_error(req, ctx);
        ctx->state = WS_WAIT_AUTH;
        return ESP_OK;
    }
    if (ctx->state == WS_WAIT_AUTH) {
        if (packet.len != 49 || payload[0] != AUTH_TYPE || memcmp(payload + 1, ctx->client_nonce, 16) != 0)
            return close_with_error(req, ctx);
        static const uint8_t zero_token[AIRKEYS_TOKEN_BYTES] = {0};
        uint8_t local_token_hash[AIRKEYS_TOKEN_BYTES];
        if (airkeys_token_hash(zero_token, local_token_hash) != ESP_OK ||
            airkeys_session_open(&ctx->session, local_token_hash, ctx->server_nonce, ctx->client_nonce, payload + 17) != ESP_OK)
            return close_with_error(req, ctx);
        const uint32_t roles = 0x000000ffu;
        airkeys_input_client_init(&ctx->input, roles);
        ctx->state = WS_AUTHENTICATED;
        uint8_t accepted[FRAME_MAX]; size_t accepted_length = 0; const uint8_t ok = 1;
        if (!airkeys_session_sign(&ctx->session, AUTH_OK_TYPE, &ok, 1, accepted, sizeof(accepted), &accepted_length) ||
            send_binary(req, accepted, accepted_length) != ESP_OK) return close_with_error(req, ctx);
        memset(ctx->client_nonce, 0, sizeof(ctx->client_nonce));
        memset(ctx->server_nonce, 0, sizeof(ctx->server_nonce));
        return ESP_OK;
    }
    if (packet.len < AIRKEYS_SESSION_OVERHEAD) return close_with_error(req, ctx);
    uint8_t verified[FRAME_MAX]; size_t verified_length = 0;
    if (!airkeys_session_verify(&ctx->session, payload, packet.len, verified, sizeof(verified), &verified_length) ||
        verified_length < 10 || verified[0] != verified[5] ||
        !airkeys_input_dispatch(&ctx->input, verified + 5, verified_length - 5, AIRKEYS_HOST_WINDOWS))
        return close_with_error(req, ctx);
    if (verified[5] == 0x06 && verified_length == 10) {
        const uint8_t status[2] = { (uint8_t)airkeys_usb_hid_host_state(), airkeys_usb_hid_lock_leds() };
        uint8_t reply[FRAME_MAX]; size_t reply_length = 0;
        if (!airkeys_session_sign(&ctx->session, 0x82, status, sizeof(status), reply, sizeof(reply), &reply_length) ||
            send_binary(req, reply, reply_length) != ESP_OK) return close_with_error(req, ctx);
    } else if (verified[5] == 0x09 && verified_length == 10) {
        uint8_t script[AIRKEYS_MACRO_MAX_SCRIPT]; size_t script_length=0;
        (void)airkeys_macro_load((char *)script,sizeof(script),&script_length);
        uint8_t reply[FRAME_MAX]; size_t reply_length=0;
        if (!airkeys_session_sign(&ctx->session,0x83,script,script_length,reply,sizeof(reply),&reply_length) ||
            send_binary(req,reply,reply_length)!=ESP_OK) return close_with_error(req,ctx);
        memset(script,0,sizeof(script));
    } else if (verified[5] == 0x08 || verified[5] == 0x07) {
        uint8_t status[2]={verified[5],ctx->input.macro_status}; uint8_t reply[FRAME_MAX]; size_t reply_length=0;
        if (!airkeys_session_sign(&ctx->session,0x84,status,sizeof(status),reply,sizeof(reply),&reply_length) ||
            send_binary(req,reply,reply_length)!=ESP_OK) return close_with_error(req,ctx);
    }
    return ESP_OK;
}

esp_err_t airkeys_websocket_register(httpd_handle_t server)
{
    const httpd_uri_t uri = { .uri = "/ws", .method = HTTP_GET, .handler = websocket_handler,
        .is_websocket = true, .ws_pre_handshake_cb = websocket_pre_handshake };
    return httpd_register_uri_handler(server, &uri);
}
