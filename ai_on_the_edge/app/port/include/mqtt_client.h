#pragma once
#include "esp_port.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct esp_mqtt_client *esp_mqtt_client_handle_t;
typedef const char *esp_event_base_t;
typedef enum { MQTT_EVENT_ANY = -1, MQTT_EVENT_ERROR = 0, MQTT_EVENT_CONNECTED, MQTT_EVENT_DISCONNECTED, MQTT_EVENT_SUBSCRIBED,
               MQTT_EVENT_UNSUBSCRIBED, MQTT_EVENT_PUBLISHED, MQTT_EVENT_DATA, MQTT_EVENT_BEFORE_CONNECT } esp_mqtt_event_id_t;
typedef enum { MQTT_CONNECTION_ACCEPTED, MQTT_CONNECTION_REFUSE_PROTOCOL, MQTT_CONNECTION_REFUSE_ID_REJECTED,
               MQTT_CONNECTION_REFUSE_SERVER_UNAVAILABLE, MQTT_CONNECTION_REFUSE_BAD_USERNAME, MQTT_CONNECTION_REFUSE_NOT_AUTHORIZED } esp_mqtt_connect_return_code_t;
typedef struct { esp_mqtt_connect_return_code_t connect_return_code; } esp_mqtt_error_codes_t;
typedef struct { esp_mqtt_event_id_t event_id; esp_mqtt_client_handle_t client; char *data; int data_len; char *topic; int topic_len;
                 int msg_id; esp_mqtt_error_codes_t *error_handle; } esp_mqtt_event_t;
typedef esp_mqtt_event_t *esp_mqtt_event_handle_t;
typedef void (*esp_event_handler_t)(void *arg, esp_event_base_t base, int32_t id, void *data);
typedef struct {
    struct { struct { const char *uri; } address;
             struct { const char *certificate; size_t certificate_len; bool skip_cert_common_name_check; } verification; } broker;
    struct { const char *username; const char *client_id;
             struct { const char *password; const char *certificate; size_t certificate_len; const char *key; size_t key_len; } authentication; } credentials;
    struct { struct { const char *topic; const char *msg; int msg_len; int qos; int retain; } last_will; int keepalive; int message_retransmit_timeout; } session;
    struct { int reconnect_timeout_ms; int timeout_ms; bool disable_auto_reconnect; } network;
    struct { int size; } buffer;
} esp_mqtt_client_config_t;
esp_mqtt_client_handle_t esp_mqtt_client_init(const esp_mqtt_client_config_t *config);
esp_err_t esp_mqtt_client_register_event(esp_mqtt_client_handle_t c, esp_mqtt_event_id_t ev, esp_event_handler_t fn, void *arg);
esp_err_t esp_mqtt_client_start(esp_mqtt_client_handle_t c);
esp_err_t esp_mqtt_client_stop(esp_mqtt_client_handle_t c);
esp_err_t esp_mqtt_client_disconnect(esp_mqtt_client_handle_t c);
esp_err_t esp_mqtt_client_destroy(esp_mqtt_client_handle_t c);
int esp_mqtt_client_subscribe(esp_mqtt_client_handle_t c, const char *topic, int qos);
int esp_mqtt_client_unsubscribe(esp_mqtt_client_handle_t c, const char *topic);
int esp_mqtt_client_publish(esp_mqtt_client_handle_t c, const char *topic, const char *data, int len, int qos, int retain);
#ifdef __cplusplus
}
#endif
