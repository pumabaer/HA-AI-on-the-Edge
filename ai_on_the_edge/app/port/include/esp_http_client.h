#pragma once
#include "esp_port.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct esp_http_client *esp_http_client_handle_t;
typedef enum { HTTP_EVENT_ERROR, HTTP_EVENT_ON_CONNECTED, HTTP_EVENT_HEADERS_SENT, HTTP_EVENT_ON_HEADER, HTTP_EVENT_ON_DATA,
               HTTP_EVENT_ON_FINISH, HTTP_EVENT_DISCONNECTED, HTTP_EVENT_REDIRECT } esp_http_client_event_id_t;
typedef struct { esp_http_client_event_id_t event_id; esp_http_client_handle_t client; void *data; int data_len; void *user_data;
                 char *header_key; char *header_value; } esp_http_client_event_t;
typedef enum { HTTP_METHOD_GET, HTTP_METHOD_POST, HTTP_METHOD_PUT } esp_http_client_method_t;
typedef enum { HTTP_AUTH_TYPE_NONE, HTTP_AUTH_TYPE_BASIC } esp_http_client_auth_type_t;
typedef struct {
    const char *url; const char *username; const char *password; esp_http_client_auth_type_t auth_type; const char *user_agent;
    esp_http_client_method_t method; int timeout_ms; esp_err_t (*event_handler)(esp_http_client_event_t *evt); int buffer_size; void *user_data;
} esp_http_client_config_t;
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config);
esp_err_t esp_http_client_set_url(esp_http_client_handle_t c, const char *url);
esp_err_t esp_http_client_set_method(esp_http_client_handle_t c, esp_http_client_method_t m);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t c, const char *key, const char *value);
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t c, const char *data, int len);
esp_err_t esp_http_client_perform(esp_http_client_handle_t c);
int esp_http_client_get_status_code(esp_http_client_handle_t c);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c);
#ifdef __cplusplus
}
#endif
