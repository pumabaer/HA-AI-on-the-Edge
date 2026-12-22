// esp_http_client replacement based on libcurl (InfluxDB, webhook)
#include "esp_http_client.h"
#include <curl/curl.h>
#include <map>
#include <string>

struct esp_http_client {
    std::string url, user, password, agent, body;
    bool basicAuth = false;
    esp_http_client_method_t method = HTTP_METHOD_GET;
    long timeout = 5000;
    esp_err_t (*handler)(esp_http_client_event_t *) = nullptr;
    void *userData = nullptr;
    std::map<std::string, std::string> headers;
    long status = 0;
};

static void emit(esp_http_client *c, esp_http_client_event_id_t id, void *data = nullptr, int len = 0, char *key = nullptr, char *value = nullptr)
{
    if (!c->handler)
        return;
    esp_http_client_event_t e = {id, c, data, len, c->userData, key, value};
    c->handler(&e);
}

static size_t on_data(char *p, size_t s, size_t n, void *ctx)
{
    emit((esp_http_client *)ctx, HTTP_EVENT_ON_DATA, p, s * n);
    return s * n;
}

static size_t on_header(char *p, size_t s, size_t n, void *ctx)
{
    std::string h(p, s * n);
    while (!h.empty() && (h.back() == '\r' || h.back() == '\n'))
        h.pop_back();
    size_t colon = h.find(": ");
    if (colon != std::string::npos) {
        std::string key = h.substr(0, colon), value = h.substr(colon + 2);
        emit((esp_http_client *)ctx, HTTP_EVENT_ON_HEADER, nullptr, 0, &key[0], &value[0]);
    }
    return s * n;
}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg)
{
    if (!cfg->url)
        return nullptr;
    auto *c = new esp_http_client;
    c->url = cfg->url;
    c->user = cfg->username ? cfg->username : "";
    c->password = cfg->password ? cfg->password : "";
    c->basicAuth = cfg->auth_type == HTTP_AUTH_TYPE_BASIC;
    c->agent = cfg->user_agent ? cfg->user_agent : "ESP32 HTTP Client/1.0";
    c->method = cfg->method;
    if (cfg->timeout_ms > 0)
        c->timeout = cfg->timeout_ms;
    c->handler = cfg->event_handler;
    c->userData = cfg->user_data;
    return c;
}
esp_err_t esp_http_client_set_url(esp_http_client_handle_t c, const char *url) { c->url = url; return ESP_OK; }
esp_err_t esp_http_client_set_method(esp_http_client_handle_t c, esp_http_client_method_t m) { c->method = m; return ESP_OK; }
esp_err_t esp_http_client_set_header(esp_http_client_handle_t c, const char *k, const char *v) { c->headers[k] = v; return ESP_OK; }
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t c, const char *d, int len) { c->body.assign(d, len); return ESP_OK; }
int esp_http_client_get_status_code(esp_http_client_handle_t c) { return c->status; }
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c) { delete c; return ESP_OK; }

esp_err_t esp_http_client_perform(esp_http_client_handle_t c)
{
    CURL *curl = curl_easy_init();
    if (!curl)
        return ESP_ERR_NO_MEM;
    curl_easy_setopt(curl, CURLOPT_URL, c->url.c_str());
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_USERAGENT, c->agent.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, c->timeout);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, c->timeout * 3);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, c);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, c);
    if (c->basicAuth && !c->user.empty()) {
        curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
        curl_easy_setopt(curl, CURLOPT_USERNAME, c->user.c_str());
        curl_easy_setopt(curl, CURLOPT_PASSWORD, c->password.c_str());
    }
    if (c->method != HTTP_METHOD_GET) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)c->body.size());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, c->body.data());
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, c->method == HTTP_METHOD_PUT ? "PUT" : "POST");
    }
    struct curl_slist *list = curl_slist_append(nullptr, "Expect:");
    for (auto &kv : c->headers)
        list = curl_slist_append(list, (kv.second.empty() ? kv.first + ";" : kv.first + ": " + kv.second).c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);

    CURLcode rc = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &c->status);
    curl_slist_free_all(list);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        ESP_LOGE("HTTP_CLIENT", "Request failed: %s", curl_easy_strerror(rc));
        emit(c, HTTP_EVENT_ERROR);
        return ESP_ERR_HTTP_CONNECT;
    }
    emit(c, HTTP_EVENT_ON_FINISH);
    return ESP_OK;
}
