#pragma once

#include "esp_err.h"
#include "esp_netif.h"

/* Answer DNS A queries with the recovery access point's IPv4 address. */
esp_err_t dns_server_start(const esp_ip4_addr_t *redirect_ip);
void dns_server_stop(void);
