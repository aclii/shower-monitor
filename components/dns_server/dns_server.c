#include "dns_server.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#define DNS_PORT 53
#define DNS_PACKET_MAX 512
#define DNS_HEADER_SIZE 12
#define DNS_ANSWER_SIZE 16
#define DNS_TYPE_A 1
#define DNS_CLASS_IN 1

static const char *TAG = "captive_dns";

static TaskHandle_t s_dns_task;
static int s_dns_socket = -1;
static volatile bool s_running;
static esp_ip4_addr_t s_redirect_ip;

static uint16_t read_u16_be(const uint8_t *data)
{
    return (uint16_t)(((uint16_t)data[0] << 8) | data[1]);
}

static void write_u16_be(uint8_t *data, uint16_t value)
{
    data[0] = (uint8_t)(value >> 8);
    data[1] = (uint8_t)value;
}

static bool parse_question(const uint8_t *packet, size_t packet_length,
                           size_t *offset, size_t *name_offset, uint16_t *type,
                           uint16_t *class_code)
{
    size_t cursor = *offset;
    *name_offset = cursor;

    while (cursor < packet_length) {
        const uint8_t label_length = packet[cursor++];
        if (label_length == 0) {
            break;
        }
        /* Query names should be plain labels. Reject pointers and malformed
         * packets. */
        if ((label_length & 0xc0U) != 0 || label_length > 63 ||
            (size_t)label_length > packet_length - cursor) {
            return false;
        }
        cursor += label_length;
    }

    if (cursor > packet_length || packet_length - cursor < 4) {
        return false;
    }
    *type = read_u16_be(packet + cursor);
    *class_code = read_u16_be(packet + cursor + 2);
    *offset = cursor + 4;
    return true;
}

static int make_dns_response(const uint8_t *query, size_t query_length,
                             uint8_t *response, size_t response_capacity)
{
    if (query_length < DNS_HEADER_SIZE || query_length > response_capacity ||
        (query[2] & 0x80U) != 0 || (query[2] & 0x78U) != 0) {
        return 0;
    }

    const uint16_t question_count = read_u16_be(query + 4);
    if (question_count == 0 ||
        question_count > (query_length - DNS_HEADER_SIZE) / 5U) {
        return 0;
    }

    size_t question_end = DNS_HEADER_SIZE;
    unsigned answer_count = 0;
    for (uint16_t index = 0; index < question_count; ++index) {
        size_t name_offset;
        uint16_t type;
        uint16_t class_code;
        if (!parse_question(query, query_length, &question_end, &name_offset,
                            &type, &class_code)) {
            return 0;
        }
        (void)name_offset;
        if (type == DNS_TYPE_A && class_code == DNS_CLASS_IN) {
            ++answer_count;
        }
    }

    if (answer_count > (response_capacity - question_end) / DNS_ANSWER_SIZE) {
        return 0;
    }
    memcpy(response, query, question_end);
    response[2] =
        (uint8_t)((query[2] & 0x01U) | 0x84U); /* QR, AA, preserve RD */
    response[3] = 0;
    write_u16_be(response + 6, (uint16_t)answer_count);
    response[8] = 0;
    response[9] = 0;
    response[10] = 0;
    response[11] = 0;

    size_t query_offset = DNS_HEADER_SIZE;
    size_t answer_offset = question_end;
    for (uint16_t index = 0; index < question_count; ++index) {
        size_t name_offset;
        uint16_t type;
        uint16_t class_code;
        if (!parse_question(query, query_length, &query_offset, &name_offset,
                            &type, &class_code)) {
            return 0;
        }
        if (type != DNS_TYPE_A || class_code != DNS_CLASS_IN) {
            continue;
        }

        response[answer_offset] =
            (uint8_t)(0xc0U | ((name_offset >> 8) & 0x3fU));
        response[answer_offset + 1] = (uint8_t)name_offset;
        write_u16_be(response + answer_offset + 2, DNS_TYPE_A);
        write_u16_be(response + answer_offset + 4, DNS_CLASS_IN);
        response[answer_offset + 6] = 0;
        response[answer_offset + 7] = 0;
        response[answer_offset + 8] = 0;
        response[answer_offset + 9] = 30;
        write_u16_be(response + answer_offset + 10, 4);
        memcpy(response + answer_offset + 12, &s_redirect_ip.addr,
               sizeof(s_redirect_ip.addr));
        answer_offset += DNS_ANSWER_SIZE;
    }

    return (int)answer_offset;
}

static void dns_server_task(void *unused)
{
    (void)unused;
    uint8_t query[DNS_PACKET_MAX];
    uint8_t response[DNS_PACKET_MAX];

    while (s_running) {
        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(s_dns_socket, &read_set);
        struct timeval timeout = {.tv_sec = 1, .tv_usec = 0};
        const int selected =
            select(s_dns_socket + 1, &read_set, NULL, NULL, &timeout);
        if (!s_running) {
            break;
        }
        if (selected == 0) {
            continue;
        }
        if (selected < 0) {
            if (errno == EINTR) {
                continue;
            }
            ESP_LOGE(TAG, "DNS socket select failed: errno=%d", errno);
            break;
        }

        struct sockaddr_in client = {0};
        socklen_t client_length = sizeof(client);
        const int received =
            recvfrom(s_dns_socket, query, sizeof(query), 0,
                     (struct sockaddr *)&client, &client_length);
        if (received <= 0) {
            if (s_running) {
                ESP_LOGW(TAG, "DNS query receive failed: errno=%d", errno);
            }
            continue;
        }

        const int response_length = make_dns_response(
            query, (size_t)received, response, sizeof(response));
        if (response_length > 0) {
            const int sent =
                sendto(s_dns_socket, response, (size_t)response_length, 0,
                       (struct sockaddr *)&client, client_length);
            if (sent < 0 && s_running) {
                ESP_LOGW(TAG, "DNS response send failed: errno=%d", errno);
            }
        }
    }

    close(s_dns_socket);
    s_dns_socket = -1;
    s_running = false;
    s_dns_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t dns_server_start(const esp_ip4_addr_t *redirect_ip)
{
    if (redirect_ip == NULL || s_dns_task != NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    const int dns_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (dns_socket < 0) {
        ESP_LOGE(TAG, "Could not create DNS socket: errno=%d", errno);
        return ESP_FAIL;
    }

    struct sockaddr_in local = {0};
    local.sin_family = AF_INET;
    local.sin_port = htons(DNS_PORT);
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(dns_socket, (struct sockaddr *)&local, sizeof(local)) < 0) {
        ESP_LOGE(TAG, "Could not bind DNS socket: errno=%d", errno);
        close(dns_socket);
        return ESP_FAIL;
    }

    s_redirect_ip = *redirect_ip;
    s_dns_socket = dns_socket;
    s_running = true;
    if (xTaskCreate(dns_server_task, "captive_dns", 4096, NULL, 5,
                    &s_dns_task) != pdPASS) {
        s_running = false;
        s_dns_socket = -1;
        close(dns_socket);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "Captive DNS responder listening on UDP port %d", DNS_PORT);
    return ESP_OK;
}

void dns_server_stop(void)
{
    if (s_dns_task != NULL) {
        s_running = false;
        (void)shutdown(s_dns_socket, SHUT_RDWR);
    }
}
