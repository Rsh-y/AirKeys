#include "captive_dns.h"

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

static const char *TAG = "airkeys_dns";
static bool started;

static uint16_t read_u16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

static void write_u16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void dns_task(void *arg)
{
    (void)arg;
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) {
        ESP_LOGE(TAG, "Could not create DNS socket");
        vTaskDelete(NULL);
        return;
    }
    struct sockaddr_in local = {0};
    local.sin_family = AF_INET;
    local.sin_port = htons(53);
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&local, sizeof(local)) != 0) {
        ESP_LOGE(TAG, "Could not bind DNS port 53");
        close(fd);
        vTaskDelete(NULL);
        return;
    }

    uint8_t packet[512];
    for (;;) {
        struct sockaddr_in peer;
        socklen_t peer_len = sizeof(peer);
        int length = recvfrom(fd, packet, sizeof(packet), 0,
                              (struct sockaddr *)&peer, &peer_len);
        if (length < 17 || (packet[2] & 0x80) || read_u16(packet + 4) != 1) continue;

        // Walk one uncompressed DNS name, then inspect its QTYPE/QCLASS.
        size_t qend = 12;
        bool valid = true;
        while (qend < (size_t)length) {
            uint8_t label = packet[qend++];
            if (label == 0) break;
            if ((label & 0xc0) || label > 63 || qend + label > (size_t)length) {
                valid = false;
                break;
            }
            qend += label;
        }
        if (!valid || qend + 4 > (size_t)length) continue;
        uint16_t qtype = read_u16(packet + qend);
        uint16_t qclass = read_u16(packet + qend + 2);
        qend += 4;
        if (qclass != 1) continue;

        bool answer_a = qtype == 1;
        write_u16(packet + 2, 0x8180); // standard successful DNS response
        write_u16(packet + 4, 1);
        write_u16(packet + 6, answer_a ? 1 : 0);
        write_u16(packet + 8, 0);
        write_u16(packet + 10, 0);
        size_t out_len = qend;
        if (answer_a && out_len + 16 <= sizeof(packet)) {
            const uint8_t answer[] = {
                0xc0, 0x0c,             // name pointer to original question
                0x00, 0x01,             // A
                0x00, 0x01,             // IN
                0x00, 0x00, 0x00, 0x3c, // TTL 60 seconds
                0x00, 0x04,             // IPv4 address length
                10, 0, 0, 1
            };
            memcpy(packet + out_len, answer, sizeof(answer));
            out_len += sizeof(answer);
        }
        (void)sendto(fd, packet, out_len, 0, (struct sockaddr *)&peer, peer_len);
    }
}

esp_err_t airkeys_captive_dns_start(void)
{
    if (started) return ESP_OK;
    if (xTaskCreate(dns_task, "airkeys_dns", 3072, NULL, 4, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    started = true;
    return ESP_OK;
}
