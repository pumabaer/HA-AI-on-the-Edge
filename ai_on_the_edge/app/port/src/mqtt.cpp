// esp-mqtt replacement based on libmosquitto
#include "mqtt_client.h"
#include <mosquitto.h>
#include <errno.h>
#include <sys/stat.h>
#include <algorithm>
#include <string>

static const char *TAG = "MQTT_CLIENT";

struct esp_mqtt_client {
    struct mosquitto *m = nullptr;
    esp_event_handler_t handler = nullptr;
    void *arg = nullptr;
    std::string host;
    int port = 1883, keepalive = 120, reconnect = 10;
};

static void emit(esp_mqtt_client *c, esp_mqtt_event_id_t id, esp_mqtt_event_t e = {})
{
    if (!c->handler)
        return;
    esp_mqtt_error_codes_t none = {};
    e.event_id = id;
    e.client = c;
    if (!e.error_handle)
        e.error_handle = &none;
    c->handler(c->arg, "MQTT_EVENTS", id, &e);
}

static int pem_password(char *, int, int, void *) { return 0; }

// The library wants certificates as files
static std::string write_pem(const char *name, const char *content)
{
    std::string file = std::string("/tmp/aiote_") + name + ".pem";
    unlink(file.c_str());
    FILE *f = fopen(file.c_str(), "wx");
    if (f) {
        fchmod(fileno(f), 0600);
        fputs(content, f);
        fclose(f);
    }
    return file;
}

esp_mqtt_client_handle_t esp_mqtt_client_init(const esp_mqtt_client_config_t *cfg)
{
    std::string uri = cfg->broker.address.uri;
    std::string scheme = "mqtt";
    size_t p = uri.find("://");
    if (p != std::string::npos) {
        scheme = uri.substr(0, p);
        uri = uri.substr(p + 3);
    }
    std::transform(scheme.begin(), scheme.end(), scheme.begin(), ::tolower);
    if (scheme != "mqtt" && scheme != "mqtts") {
        ESP_LOGE(TAG, "Unsupported scheme '%s', use mqtt:// or mqtts://", scheme.c_str());
        return nullptr;
    }
    const bool tls = scheme == "mqtts";
    uri = uri.substr(0, uri.find('/'));

    auto *c = new esp_mqtt_client;
    std::string user = cfg->credentials.username ? cfg->credentials.username : "";
    std::string pass = cfg->credentials.authentication.password ? cfg->credentials.authentication.password : "";
    if ((p = uri.rfind('@')) != std::string::npos) {
        std::string cred = uri.substr(0, p);
        uri = uri.substr(p + 1);
        if (user.empty()) {
            user = cred.substr(0, cred.find(':'));
            pass = cred.find(':') == std::string::npos ? "" : cred.substr(cred.find(':') + 1);
        }
    }
    c->port = tls ? 8883 : 1883;
    p = uri.rfind(':');
    if (p != std::string::npos && uri.find(']', p) == std::string::npos) {
        c->port = atoi(uri.c_str() + p + 1);
        uri = uri.substr(0, p);
    }
    if (uri.size() > 1 && uri.front() == '[' && uri.back() == ']')
        uri = uri.substr(1, uri.size() - 2);
    c->host = uri;
    if (cfg->session.keepalive)
        c->keepalive = std::max(5, cfg->session.keepalive);
    if (cfg->network.reconnect_timeout_ms)
        c->reconnect = std::max(1, cfg->network.reconnect_timeout_ms / 1000);

    c->m = mosquitto_new(cfg->credentials.client_id, true, c);
    if (!c->m) {
        delete c;
        return nullptr;
    }
    if (!user.empty())
        mosquitto_username_pw_set(c->m, user.c_str(), pass.c_str());
    auto &will = cfg->session.last_will;
    if (will.topic)
        mosquitto_will_set(c->m, will.topic, will.msg_len, will.msg, will.qos, will.retain);
    if (tls) {
        auto &auth = cfg->credentials.authentication;
        std::string ca, crt, key;
        if (cfg->broker.verification.certificate)
            ca = write_pem("ca", cfg->broker.verification.certificate);
        if (auth.certificate && auth.key) {
            crt = write_pem("client", auth.certificate);
            key = write_pem("key", auth.key);
        }
        int rc = mosquitto_tls_set(c->m, ca.empty() ? nullptr : ca.c_str(), ca.empty() ? "/etc/ssl/certs" : nullptr,
                                   crt.empty() ? nullptr : crt.c_str(), key.empty() ? nullptr : key.c_str(), pem_password);
        if (rc != MOSQ_ERR_SUCCESS)
            ESP_LOGE(TAG, "TLS setup failed: %s", mosquitto_strerror(rc));
        mosquitto_tls_insecure_set(c->m, cfg->broker.verification.skip_cert_common_name_check);
    }

    mosquitto_connect_callback_set(c->m, [](struct mosquitto *, void *o, int rc) {
        if (rc == 0) {
            emit((esp_mqtt_client *)o, MQTT_EVENT_CONNECTED);
            return;
        }
        esp_mqtt_error_codes_t err = {(esp_mqtt_connect_return_code_t)rc};
        esp_mqtt_event_t e = {};
        e.error_handle = &err;
        emit((esp_mqtt_client *)o, MQTT_EVENT_ERROR, e);
    });
    mosquitto_disconnect_callback_set(c->m, [](struct mosquitto *, void *o, int rc) {
        if (rc != 0)
            emit((esp_mqtt_client *)o, MQTT_EVENT_DISCONNECTED);
    });
    mosquitto_message_callback_set(c->m, [](struct mosquitto *, void *o, const struct mosquitto_message *msg) {
        std::string payload((const char *)msg->payload, msg->payloadlen); // guarantees termination
        esp_mqtt_event_t e = {};
        e.topic = msg->topic;
        e.topic_len = strlen(msg->topic);
        e.data = &payload[0];
        e.data_len = payload.size();
        e.msg_id = msg->mid;
        emit((esp_mqtt_client *)o, MQTT_EVENT_DATA, e);
    });
    return c;
}

esp_err_t esp_mqtt_client_register_event(esp_mqtt_client_handle_t c, esp_mqtt_event_id_t, esp_event_handler_t fn, void *arg)
{
    c->handler = fn;
    c->arg = arg;
    return ESP_OK;
}

esp_err_t esp_mqtt_client_start(esp_mqtt_client_handle_t c)
{
    mosquitto_reconnect_delay_set(c->m, c->reconnect, c->reconnect, false);
    int rc = mosquitto_connect_async(c->m, c->host.c_str(), c->port, c->keepalive);
    if (rc != MOSQ_ERR_SUCCESS)
        ESP_LOGW(TAG, "Connection to %s:%d failed: %s. Retrying...", c->host.c_str(), c->port,
                 rc == MOSQ_ERR_ERRNO ? strerror(errno) : mosquitto_strerror(rc));
    if (rc == MOSQ_ERR_INVAL)
        return ESP_FAIL;
    return mosquitto_loop_start(c->m) == MOSQ_ERR_SUCCESS ? ESP_OK : ESP_FAIL;
}

esp_err_t esp_mqtt_client_disconnect(esp_mqtt_client_handle_t c) { mosquitto_disconnect(c->m); return ESP_OK; }
esp_err_t esp_mqtt_client_stop(esp_mqtt_client_handle_t c)
{
    mosquitto_disconnect(c->m);
    mosquitto_loop_stop(c->m, false);
    return ESP_OK;
}
esp_err_t esp_mqtt_client_destroy(esp_mqtt_client_handle_t c)
{
    mosquitto_destroy(c->m);
    delete c;
    return ESP_OK;
}
int esp_mqtt_client_subscribe(esp_mqtt_client_handle_t c, const char *topic, int qos)
{
    int mid = 0;
    return mosquitto_subscribe(c->m, &mid, topic, qos) == MOSQ_ERR_SUCCESS ? mid : -1;
}
int esp_mqtt_client_unsubscribe(esp_mqtt_client_handle_t c, const char *topic)
{
    int mid = 0;
    return mosquitto_unsubscribe(c->m, &mid, topic) == MOSQ_ERR_SUCCESS ? mid : -1;
}
int esp_mqtt_client_publish(esp_mqtt_client_handle_t c, const char *topic, const char *data, int len, int qos, int retain)
{
    int mid = 0;
    if (len == 0 && data)
        len = strlen(data);
    return mosquitto_publish(c->m, &mid, topic, len, data, qos, retain) == MOSQ_ERR_SUCCESS ? mid : -1;
}
