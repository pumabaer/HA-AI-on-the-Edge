// esp_http_server replacement.
// Like on the ESP32, handlers run one at a time (they share buffers). Only the live stream runs in parallel.
#include "esp_http_server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static const char *TAG = "HTTPD";
static const int MAX_CONNECTIONS = 64;
static const int KEEP_ALIVE_SECONDS = 30;

struct Server {
    int fd = -1;
    std::vector<httpd_uri_t> handlers;
    std::vector<std::string> uris;
    std::mutex handlerMutex;
    std::atomic<int> connections{0};
    int timeout = 5;
};

struct Conn {
    int fd = -1;
    std::string buf; // received, not yet consumed
    int timeout = 5;
};

struct Aux {
    Conn *conn;
    std::map<std::string, std::string> headers; // lower case names
    size_t bodyLeft = 0;
    std::string status = HTTPD_200;
    std::string type = HTTPD_TYPE_TEXT;
    std::vector<std::pair<std::string, std::string>> respHeaders;
    std::string body;       // collected chunks
    std::string prefix;     // Home Assistant ingress path, empty on direct access
    bool stream = false;
    bool headerSent = false;
    bool complete = false;  // all chunks collected
    bool sent = false;      // response is on the wire
    bool failed = false;
    bool keepAlive = true;
    bool head = false;
};
static Aux *aux(httpd_req_t *r) { return (Aux *)r->aux; }

static std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), ::tolower);
    return s;
}

static bool send_all(Conn *c, const char *data, size_t len)
{
    while (len > 0) {
        ssize_t n = send(c->fd, data, len, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR)
                continue;
            return false; // includes the send timeout of the socket
        }
        data += n;
        len -= n;
    }
    return true;
}

// returns >0 bytes, 0 closed, -1 error, -3 timeout
static int recv_some(Conn *c, char *buf, size_t len, int seconds)
{
    struct pollfd p = {c->fd, POLLIN, 0};
    int rc = poll(&p, 1, seconds * 1000);
    if (rc == 0)
        return HTTPD_SOCK_ERR_TIMEOUT;
    if (rc < 0)
        return HTTPD_SOCK_ERR_FAIL;
    ssize_t n = recv(c->fd, buf, len, 0);
    return n < 0 ? HTTPD_SOCK_ERR_FAIL : (int)n;
}

static void replace_all(std::string &s, const std::string &from, const std::string &to)
{
    for (size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos; pos += to.size())
        s.replace(pos, from.size(), to);
}

static std::string make_header(httpd_req_t *r, bool chunked, size_t len)
{
    Aux *a = aux(r);
    std::string h = "HTTP/1.1 " + a->status + "\r\nContent-Type: " + a->type + "\r\n";
    for (auto &kv : a->respHeaders) {
        std::string name = lower(kv.first), value = kv.second;
        if (name == "connection" || name == "content-length")
            continue;
        if (!a->prefix.empty()) {
            // Would wipe the login of the whole Home Assistant frontend, which shares the origin
            if (name == "clear-site-data")
                continue;
            if (name == "location" && value[0] == '/')
                value = a->prefix + value;
        }
        h += kv.first + ": " + value + "\r\n";
    }
    h += chunked ? "Transfer-Encoding: chunked\r\n" : "Content-Length: " + std::to_string(len) + "\r\n";
    h += a->keepAlive ? "Connection: keep-alive\r\n\r\n" : "Connection: close\r\n\r\n";
    return h;
}

static esp_err_t send_response(httpd_req_t *r, std::string body)
{
    Aux *a = aux(r);
    if (a->sent)
        return ESP_FAIL;
    a->sent = a->complete = true;
    // The firmware creates some pages with absolute links. Those need the ingress path in front.
    if (!a->prefix.empty() && a->type.rfind("text/html", 0) == 0) {
        for (const char *attr : {"href=\"", "src=\"", "action=\"", "location.href='", "window.open('"})
            replace_all(body, std::string(attr) + "/", std::string(attr) + a->prefix + "/");
    }
    std::string out = make_header(r, false, body.size());
    if (!a->head)
        out += body;
    if (!send_all(a->conn, out.data(), out.size())) {
        a->failed = true;
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, ssize_t len)
{
    if (len == HTTPD_RESP_USE_STRLEN)
        len = buf ? strlen(buf) : 0;
    return send_response(r, std::string(buf ? buf : "", buf ? len : 0));
}

esp_err_t httpd_resp_send_chunk(httpd_req_t *r, const char *buf, ssize_t len)
{
    Aux *a = aux(r);
    if (len == HTTPD_RESP_USE_STRLEN)
        len = buf ? strlen(buf) : 0;
    if (!buf)
        len = 0;
    if (a->failed || a->sent)
        return ESP_FAIL;

    if (!a->stream) { // collect, sent in one go after the handler has released the lock
        if (a->complete)
            return ESP_FAIL;
        if (len == 0)
            a->complete = true;
        else
            a->body.append(buf, len);
        return ESP_OK;
    }

    std::string out;
    if (!a->headerSent) {
        a->headerSent = true;
        out = make_header(r, true, 0);
    }
    char size[24];
    snprintf(size, sizeof(size), "%zx\r\n", (size_t)len);
    out += size;
    if (len)
        out.append(buf, len);
    out += "\r\n";
    if (len == 0)
        a->sent = a->complete = true;
    if (!send_all(a->conn, out.data(), out.size())) {
        a->failed = true;
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) { aux(r)->status = s; return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { aux(r)->type = t; return ESP_OK; }
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *f, const char *v) { aux(r)->respHeaders.push_back({f, v}); return ESP_OK; }

esp_err_t httpd_resp_send_err(httpd_req_t *r, httpd_err_code_t code, const char *msg)
{
    static const char *const text[HTTPD_ERR_CODE_MAX][2] = {
        {"500 Internal Server Error", "Server has encountered an unexpected error"},
        {"501 Method Not Implemented", "Request method is not supported by server"},
        {"505 Version Not Supported", "HTTP version not supported by server"},
        {"400 Bad Request", "Bad request syntax"},
        {"401 Unauthorized", "No permission -- see authorization schemes"},
        {"403 Forbidden", "Request forbidden -- authorization will not help"},
        {"404 Not Found", "Nothing matches the given URI"},
        {"405 Method Not Allowed", "Specified method is invalid for this resource"},
        {"408 Request Timeout", "Server closed this connection"},
        {"411 Length Required", "Client must specify Content-Length"},
        {"413 Content Too Large", "Content is too large"},
        {"414 URI Too Long", "URI is too long"},
        {"431 Request Header Fields Too Large", "Header fields are too long"}};
    Aux *a = aux(r);
    if (a->sent || a->headerSent)
        return ESP_FAIL;
    a->status = text[code][0];
    a->type = HTTPD_TYPE_TEXT;
    return send_response(r, msg ? msg : text[code][1]);
}

// ---------- request ----------
int httpd_req_recv(httpd_req_t *r, char *buf, size_t len)
{
    Aux *a = aux(r);
    len = std::min(len, a->bodyLeft);
    if (len == 0)
        return 0;
    int n;
    if (!a->conn->buf.empty()) {
        n = std::min(len, a->conn->buf.size());
        memcpy(buf, a->conn->buf.data(), n);
        a->conn->buf.erase(0, n);
    }
    else {
        n = recv_some(a->conn, buf, len, a->conn->timeout);
    }
    if (n > 0)
        a->bodyLeft -= n;
    return n;
}

size_t httpd_req_get_hdr_value_len(httpd_req_t *r, const char *field)
{
    auto it = aux(r)->headers.find(lower(field));
    return it == aux(r)->headers.end() ? 0 : it->second.size();
}

static esp_err_t copy_value(const std::string &s, char *val, size_t len)
{
    if (len == 0)
        return ESP_ERR_INVALID_ARG;
    size_t n = std::min(s.size(), len - 1);
    memcpy(val, s.data(), n);
    val[n] = 0;
    return n < s.size() ? ESP_ERR_INVALID_SIZE : ESP_OK; // truncated
}

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *field, char *val, size_t len)
{
    auto it = aux(r)->headers.find(lower(field));
    return it == aux(r)->headers.end() ? ESP_ERR_NOT_FOUND : copy_value(it->second, val, len);
}

size_t httpd_req_get_url_query_len(httpd_req_t *r)
{
    const char *q = strchr(r->uri, '?');
    return q ? strlen(q + 1) : 0;
}

esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *buf, size_t len)
{
    const char *q = strchr(r->uri, '?');
    return q && q[1] ? copy_value(q + 1, buf, len) : ESP_ERR_NOT_FOUND;
}

esp_err_t httpd_query_key_value(const char *qry, const char *key, char *val, size_t len)
{
    if (!qry || !key || !val)
        return ESP_ERR_INVALID_ARG;
    const size_t keyLen = strlen(key);
    while (*qry) {
        const char *end = strchr(qry, '&');
        if (!end)
            end = qry + strlen(qry);
        const char *eq = (const char *)memchr(qry, '=', end - qry);
        if (eq && (size_t)(eq - qry) == keyLen && strncasecmp(qry, key, keyLen) == 0)
            return copy_value(std::string(eq + 1, end), val, len);
        qry = *end ? end + 1 : end;
    }
    return ESP_ERR_NOT_FOUND;
}

bool httpd_uri_match_wildcard(const char *tmpl, const char *uri, size_t len)
{
    size_t t = strlen(tmpl);
    if (t && tmpl[t - 1] == '*')
        return len >= t - 1 && strncmp(tmpl, uri, t - 1) == 0;
    return len == t && strncmp(tmpl, uri, len) == 0;
}

// On the ESP32 the web server can only reach the SD card. Here ".." would lead into the container file system.
static bool is_traversal(const std::string &uri)
{
    std::string s;
    for (size_t i = 0; i < uri.size(); i++) {
        if (uri[i] == '%' && i + 2 < uri.size() && isxdigit(uri[i + 1]) && isxdigit(uri[i + 2])) {
            s += (char)strtol(uri.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        }
        else {
            s += uri[i] == '\\' ? '/' : uri[i];
        }
    }
    return s.find("../") != std::string::npos || s.find("/..") != std::string::npos || s.find('\0') != std::string::npos;
}

// ---------- connection handling ----------
static bool handle_request(Server *srv, Conn *c)
{
    size_t end;
    char tmp[4096];
    while ((end = c->buf.find("\r\n\r\n")) == std::string::npos) {
        if (c->buf.size() > 64 * 1024)
            return false;
        int n = recv_some(c, tmp, sizeof(tmp), KEEP_ALIVE_SECONDS);
        if (n <= 0)
            return false;
        c->buf.append(tmp, n);
    }
    std::string head = c->buf.substr(0, end);
    c->buf.erase(0, end + 4);

    httpd_req_t req = {};
    Aux a;
    a.conn = c;
    req.aux = &a;
    req.handle = srv;

    size_t lineEnd = head.find("\r\n");
    std::string line = head.substr(0, lineEnd);
    size_t s1 = line.find(' '), s2 = line.rfind(' ');
    if (s1 == std::string::npos || s2 <= s1)
        return false;
    std::string method = line.substr(0, s1), uri = line.substr(s1 + 1, s2 - s1 - 1), version = line.substr(s2 + 1);

    while (lineEnd != std::string::npos) {
        size_t start = lineEnd + 2;
        lineEnd = head.find("\r\n", start);
        std::string h = head.substr(start, lineEnd == std::string::npos ? std::string::npos : lineEnd - start);
        size_t colon = h.find(':');
        if (colon == std::string::npos)
            continue;
        size_t v = h.find_first_not_of(" \t", colon + 1);
        a.headers[lower(h.substr(0, colon))] = v == std::string::npos ? "" : h.substr(v);
    }

    a.keepAlive = version == "HTTP/1.1" ? lower(a.headers["connection"]) != "close" : false;
    a.head = method == "HEAD";
    std::string prefix = a.headers["x-ingress-path"];
    if (!prefix.empty() && prefix[0] == '/' && prefix.find_first_of("\"'<> ") == std::string::npos)
        a.prefix = prefix;
    a.bodyLeft = strtoul(a.headers["content-length"].c_str(), nullptr, 10);
    req.content_len = a.bodyLeft;

    if (uri.size() > HTTPD_MAX_URI_LEN) {
        a.keepAlive = false;
        httpd_resp_send_err(&req, HTTPD_414_URI_TOO_LONG, nullptr);
        return false;
    }
    if (a.headers.count("transfer-encoding")) {
        a.keepAlive = false;
        httpd_resp_send_err(&req, HTTPD_411_LENGTH_REQUIRED, nullptr);
        return false;
    }
    if (uri.empty() || uri[0] != '/' || is_traversal(uri)) {
        a.keepAlive = false;
        httpd_resp_send_err(&req, HTTPD_400_BAD_REQUEST, nullptr);
        return false;
    }
    strcpy(req.uri, uri.c_str());
    req.method = method == "GET" || method == "HEAD" ? HTTP_GET : method == "POST" ? HTTP_POST : method == "PUT" ? HTTP_PUT : method == "DELETE" ? HTTP_DELETE : -1;

    const size_t pathLen = strcspn(req.uri, "?");
    const httpd_uri_t *match = nullptr;
    bool pathKnown = false;
    for (auto &h : srv->handlers) {
        if (!httpd_uri_match_wildcard(h.uri, req.uri, pathLen))
            continue;
        pathKnown = true;
        if (h.method == req.method) {
            match = &h;
            break;
        }
    }

    if (!match) {
        httpd_resp_send_err(&req, pathKnown ? HTTPD_405_METHOD_NOT_ALLOWED : HTTPD_404_NOT_FOUND, nullptr);
    }
    else {
        req.user_ctx = match->user_ctx;
        a.stream = strcmp(match->uri, "/stream") == 0;
        std::unique_lock<std::mutex> lock(srv->handlerMutex, std::defer_lock);
        if (!a.stream)
            lock.lock();
        match->handler(&req);
    }

    if (a.stream) {
        if (!a.sent && a.headerSent && !a.failed)
            httpd_resp_send_chunk(&req, nullptr, 0);
    }
    else if (!a.sent) {
        send_response(&req, std::move(a.body));
    }
    return a.keepAlive && !a.failed && a.bodyLeft == 0;
}

static void connection(Server *srv, int fd)
{
    Conn c;
    c.fd = fd;
    c.timeout = srv->timeout;
    struct timeval tv = {srv->timeout, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    while (handle_request(srv, &c)) {
    }
    close(fd);
    srv->connections--;
}

esp_err_t httpd_start(httpd_handle_t *handle, const httpd_config_t *config)
{
    auto *srv = new Server;
    srv->timeout = config->recv_wait_timeout ? config->recv_wait_timeout : 5;
    const char *env = getenv("AIOTE_PORT");
    int port = env ? atoi(env) : config->server_port;

    srv->fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    int one = 1;
    setsockopt(srv->fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = INADDR_ANY;
    if (bind(srv->fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(srv->fd, 32) != 0) {
        ESP_LOGE(TAG, "Can not listen on port %d: %s", port, strerror(errno));
        close(srv->fd);
        delete srv;
        return ESP_FAIL;
    }
    srv->handlers.reserve(64); // handlers get registered while the server is already running
    srv->uris.reserve(64);
    std::thread([srv] {
        while (true) {
            int fd = accept4(srv->fd, nullptr, nullptr, SOCK_CLOEXEC);
            if (fd < 0) {
                usleep(100000);
                continue;
            }
            if (srv->connections >= MAX_CONNECTIONS) {
                close(fd);
                continue;
            }
            srv->connections++;
            std::thread(connection, srv, fd).detach();
        }
    }).detach();
    *handle = srv;
    return ESP_OK;
}

esp_err_t httpd_stop(httpd_handle_t) { return ESP_OK; }

esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *uri)
{
    auto *srv = (Server *)handle;
    if (!srv)
        return ESP_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lock(srv->handlerMutex);
    if (srv->handlers.size() == srv->handlers.capacity()) {
        ESP_LOGE(TAG, "Too many URI handlers");
        return ESP_FAIL;
    }
    srv->uris.push_back(uri->uri);
    httpd_uri_t copy = *uri;
    copy.uri = srv->uris.back().c_str();
    srv->handlers.push_back(copy);
    return ESP_OK;
}
