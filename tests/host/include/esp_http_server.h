#pragma once

#include <stddef.h>

#include "esp_err.h"

typedef void *httpd_handle_t;
typedef struct httpd_req httpd_req_t;
typedef enum { HTTP_GET } httpd_method_t;
typedef enum { HTTPD_500_INTERNAL_SERVER_ERROR = 500 } httpd_err_code_t;
typedef struct {
    const char *uri;
    httpd_method_t method;
    esp_err_t (*handler)(httpd_req_t *request);
} httpd_uri_t;

esp_err_t httpd_register_uri_handler(httpd_handle_t server,
                                     const httpd_uri_t *route);
esp_err_t httpd_resp_set_type(httpd_req_t *request, const char *type);
esp_err_t httpd_resp_set_hdr(httpd_req_t *request, const char *name,
                             const char *value);
esp_err_t httpd_resp_send(httpd_req_t *request, const char *data,
                          ptrdiff_t length);
esp_err_t httpd_resp_send_chunk(httpd_req_t *request, const char *data,
                                ptrdiff_t length);
esp_err_t httpd_resp_send_err(httpd_req_t *request, httpd_err_code_t code,
                              const char *message);
