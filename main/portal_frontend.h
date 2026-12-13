#pragma once

#include "esp_err.h"
#include "esp_http_server.h"

#define PORTAL_FRONTEND_URI_COUNT 4U

/** Register the embedded frontend and its public device metadata endpoint.
 *  Requires a running HTTP server, initialized settings, and four free URI
 *  handlers. Call once per server, before accepting browser requests.
 *  Returns the first registration error; the caller must stop the server on
 *  failure to remove partially registered handlers. No NVS writes are made.
 */
esp_err_t portal_frontend_register(httpd_handle_t server);

/** Send current public device metadata with JSON escaping and no-store caching.
 *  Used for bootstrap reads and the result of a successful location save.
 *  Call from an HTTP handler after initializing device configuration.
 */
esp_err_t portal_frontend_send_metadata(httpd_req_t *request);
