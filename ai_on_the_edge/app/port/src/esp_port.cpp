// System part of the ESP-IDF compatibility layer: tasks, logging, storage, GPIO, time.
#define ESP_PORT_IMPLEMENTATION
#include "esp_port.h"

#include <dirent.h>
#include <pthread.h>
#include <stdarg.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// ---------- errors / logging ----------
const char *esp_err_to_name(esp_err_t code)
{
    switch (code) {
    case ESP_OK: return "ESP_OK";
    case ESP_FAIL: return "ESP_FAIL";
    case ESP_ERR_NO_MEM: return "ESP_ERR_NO_MEM";
    case ESP_ERR_INVALID_ARG: return "ESP_ERR_INVALID_ARG";
    case ESP_ERR_INVALID_STATE: return "ESP_ERR_INVALID_STATE";
    case ESP_ERR_NOT_FOUND: return "ESP_ERR_NOT_FOUND";
    case ESP_ERR_TIMEOUT: return "ESP_ERR_TIMEOUT";
    case ESP_ERR_HTTP_CONNECT: return "ESP_ERR_HTTP_CONNECT";
    default: return "ERROR";
    }
}

void esp_log_level_set(const char *, esp_log_level_t) {}
esp_log_level_t esp_log_level_get(const char *) { return ESP_LOG_INFO; }

void esp_port_log(esp_log_level_t level, const char *tag, const char *fmt, ...)
{
    static const bool debug = getenv("AIOTE_DEBUG") != nullptr;
    if (level > (debug ? ESP_LOG_DEBUG : ESP_LOG_INFO))
        return;
    // The basic auth module logs the credentials at info level. Keep them out of the add-on log.
    if (level > ESP_LOG_WARN && strcmp(tag, "HTTPAUTH") == 0)
        return;

    char ts[32];
    time_t now = time(nullptr);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm);

    static std::mutex mtx;
    std::lock_guard<std::mutex> lock(mtx);
    printf("%s %c [%s] ", ts, " EWIDV"[level], tag);
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    printf("\n");
    fflush(stdout);
}

// ---------- tasks ----------
struct esp_port_task {
    TaskFunction_t fn = nullptr;
    void *arg = nullptr;
    std::mutex mtx;
    std::condition_variable cv;
    bool abortDelay = false;
    bool deleted = false;
    bool inDelay = false;
};
static thread_local esp_port_task *currentTask = nullptr;

static void *task_entry(void *p)
{
    currentTask = (esp_port_task *)p;
    currentTask->fn(currentTask->arg);
    return nullptr; // task objects stay allocated, handles may still be in use
}

BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t, void *arg, UBaseType_t, TaskHandle_t *out)
{
    auto *task = new esp_port_task;
    task->fn = fn;
    task->arg = arg;
    if (out)
        *out = task;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 8 * 1024 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t thread;
    int rc = pthread_create(&thread, &attr, task_entry, task);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        if (out)
            *out = nullptr;
        delete task;
        return pdFAIL;
    }
    pthread_setname_np(thread, std::string(name).substr(0, 15).c_str());
    return pdPASS;
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio, TaskHandle_t *out, BaseType_t)
{
    return xTaskCreate(fn, name, stack, arg, prio, out);
}

void vTaskDelay(TickType_t ticks)
{
    esp_port_task *task = currentTask;
    if (!task) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ticks));
        return;
    }
    {
        std::unique_lock<std::mutex> lock(task->mtx);
        task->inDelay = true;
        task->abortDelay = false;
        task->cv.wait_for(lock, std::chrono::milliseconds(ticks), [&] { return task->abortDelay || task->deleted; });
        task->inDelay = false;
        if (!task->deleted)
            return;
    }
    pthread_exit(nullptr);
}

BaseType_t xTaskAbortDelay(TaskHandle_t task)
{
    if (!task)
        return pdFAIL;
    std::lock_guard<std::mutex> lock(task->mtx);
    if (!task->inDelay)
        return pdFAIL;
    task->abortDelay = true;
    task->cv.notify_all();
    return pdPASS;
}

// Other tasks end at their next vTaskDelay(): killing a thread at an arbitrary point could leave locks held.
void vTaskDelete(TaskHandle_t task)
{
    if (task == nullptr || task == currentTask)
        pthread_exit(nullptr);
    std::lock_guard<std::mutex> lock(task->mtx);
    task->deleted = true;
    task->cv.notify_all();
}

struct esp_port_queue {
    std::mutex mtx;
    std::condition_variable cv;
    std::deque<std::vector<uint8_t>> items;
    size_t length, itemSize;
};
QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize)
{
    auto *q = new esp_port_queue;
    q->length = length;
    q->itemSize = itemSize;
    return q;
}
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    std::unique_lock<std::mutex> lock(q->mtx);
    if (!q->cv.wait_for(lock, std::chrono::milliseconds(wait), [&] { return !q->items.empty(); }))
        return pdFAIL;
    memcpy(item, q->items.front().data(), q->itemSize);
    q->items.pop_front();
    return pdPASS;
}
BaseType_t xQueueSendToBackFromISR(QueueHandle_t q, const void *item, BaseType_t *)
{
    std::lock_guard<std::mutex> lock(q->mtx);
    if (q->items.size() >= q->length)
        return pdFAIL;
    q->items.emplace_back((const uint8_t *)item, (const uint8_t *)item + q->itemSize);
    q->cv.notify_one();
    return pdPASS;
}
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q)
{
    std::lock_guard<std::mutex> lock(q->mtx);
    return q->items.size();
}

// ---------- memory / chip ----------
size_t heap_caps_get_free_size(uint32_t)
{
    size_t kb = 0;
    if (FILE *f = fopen("/proc/meminfo", "r")) {
        char line[128];
        while (fgets(line, sizeof(line), f))
            if (sscanf(line, "MemAvailable: %zu kB", &kb) == 1)
                break;
        fclose(f);
    }
    // The application prints this into fixed size buffers and expects a plausible 32 bit value
    return std::min<size_t>(kb * 1024, 2000000000);
}
size_t heap_caps_get_largest_free_block(uint32_t caps) { return heap_caps_get_free_size(caps); }
size_t heap_caps_get_minimum_free_size(uint32_t caps) { return heap_caps_get_free_size(caps); }
esp_err_t esp_psram_init(void) { return ESP_OK; }
size_t esp_psram_get_size(void)
{
    struct sysinfo si;
    sysinfo(&si);
    return std::min<uint64_t>((uint64_t)si.totalram * si.mem_unit, 2000000000);
}

esp_reset_reason_t esp_reset_reason(void)
{
    const char *r = getenv("AIOTE_RESET_REASON");
    if (r && strcmp(r, "reboot") == 0)
        return ESP_RST_SW;
    if (r && strcmp(r, "crash") == 0)
        return ESP_RST_PANIC;
    return ESP_RST_POWERON;
}

void esp_restart(void)
{
    fflush(stdout);
    _exit(ESP_PORT_EXIT_REBOOT);
}

int64_t esp_timer_get_time(void)
{
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
}

void esp_chip_info(esp_chip_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->cores = std::thread::hardware_concurrency();
}

// Docker assigns a new MAC address to every new container. Keep a random, locally administered one instead.
esp_err_t esp_read_mac(uint8_t *mac, esp_mac_type_t)
{
    static std::mutex mtx;
    std::lock_guard<std::mutex> lock(mtx);
    static uint8_t cached[6];
    static bool valid = false;
    if (!valid) {
        const char *dir = getenv("AIOTE_DATA");
        std::string file = std::string(dir ? dir : "/data") + "/mac";
        FILE *f = fopen(file.c_str(), "rb");
        valid = f && fread(cached, 1, 6, f) == 6;
        if (f)
            fclose(f);
        if (!valid) {
            if (getrandom(cached, 6, 0) != 6)
                return ESP_FAIL;
            cached[0] = (cached[0] & 0xFC) | 0x02;
            if ((f = fopen(file.c_str(), "wb"))) {
                fwrite(cached, 1, 6, f);
                fclose(f);
            }
            valid = true;
        }
    }
    memcpy(mac, cached, 6);
    return ESP_OK;
}
esp_err_t esp_efuse_mac_get_default(uint8_t *mac) { return esp_read_mac(mac, ESP_MAC_WIFI_STA); }

uint16_t esp_rom_crc16_le(uint16_t crc, uint8_t const *buf, uint32_t len)
{
    crc = ~crc;
    while (len--) {
        crc ^= *buf++;
        for (int i = 0; i < 8; i++)
            crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1;
    }
    return ~crc;
}

// Same contract as mbedtls_base64_encode(): *olen is the required size including the terminating zero if dst is too small
int esp_crypto_base64_encode(unsigned char *dst, size_t dlen, size_t *olen, const unsigned char *src, size_t slen)
{
    static const char tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t need = (slen + 2) / 3 * 4 + 1;
    if (dlen < need || !dst) {
        *olen = need;
        return -0x002A;
    }
    unsigned char *p = dst;
    for (size_t i = 0; i < slen; i += 3) {
        uint32_t v = src[i] << 16 | (i + 1 < slen ? src[i + 1] << 8 : 0) | (i + 2 < slen ? src[i + 2] : 0);
        *p++ = tab[v >> 18 & 63];
        *p++ = tab[v >> 12 & 63];
        *p++ = i + 1 < slen ? tab[v >> 6 & 63] : '=';
        *p++ = i + 2 < slen ? tab[v & 63] : '=';
    }
    *p = 0;
    *olen = p - dst;
    return 0;
}

// CPU frequency is a setting of the host, the configured value is only stored
static esp_pm_config_t pmConfig = {160, 160, false};
esp_err_t esp_pm_get_configuration(void *cfg) { memcpy(cfg, &pmConfig, sizeof(pmConfig)); return ESP_OK; }
esp_err_t esp_pm_configure(const void *cfg) { memcpy(&pmConfig, cfg, sizeof(pmConfig)); return ESP_OK; }

// Fahrenheit like the ESP32 ROM function. 0 °C if the host has no temperature sensor (typical for virtual machines).
uint8_t temprature_sens_read(void)
{
    long milli = 0;
    for (int i = 0; i < 10 && milli <= 0; i++) {
        std::string file = "/sys/class/thermal/thermal_zone" + std::to_string(i) + "/temp";
        if (FILE *f = fopen(file.c_str(), "r")) {
            if (fscanf(f, "%ld", &milli) != 1)
                milli = 0;
            fclose(f);
        }
    }
    double fahrenheit = milli / 1000.0 * 1.8 + 32;
    return (uint8_t)std::min(255.0, std::max(32.0, fahrenheit + 0.99));
}

// ---------- storage ----------
#define CLUSTER_BYTES (64 * 1024)
#define SECTOR_BYTES 512
static bool storage_stat(struct statvfs *st) { return statvfs("/sdcard/", st) == 0; }

int f_getfree(const char *, DWORD *nclst, FATFS **fatfs)
{
    static thread_local FATFS fs;
    struct statvfs st = {};
    storage_stat(&st);
    fs.ssize = SECTOR_BYTES;
    fs.csize = CLUSTER_BYTES / SECTOR_BYTES;
    // The application multiplies in 32 bit, limit to what fits (just below 2 TB)
    const uint64_t limit = 0xffffffffULL / fs.csize;
    fs.n_fatent = std::min<uint64_t>((uint64_t)st.f_blocks * st.f_frsize / CLUSTER_BYTES, limit - 2) + 2;
    *nclst = std::min<uint64_t>((uint64_t)st.f_bavail * st.f_frsize / CLUSTER_BYTES, limit);
    *fatfs = &fs;
    return 0;
}

bool esp_port_storage_info(sdmmc_card_t *card)
{
    struct statvfs st;
    if (!storage_stat(&st))
        return false;
    memset(card, 0, sizeof(*card));
    strcpy(card->cid.name, "HA");
    card->csd.sector_size = SECTOR_BYTES;
    card->csd.capacity = std::min<uint64_t>((uint64_t)st.f_blocks * st.f_frsize / SECTOR_BYTES, 0x7fffffff);
    return true;
}

struct esp_port_dir {
    struct dirent **entries;
    int count, pos;
    std::string path;
};
esp_port_dir *esp_port_opendir(const char *path)
{
    auto *d = new esp_port_dir{nullptr, 0, 0, path};
    d->count = scandir(path, &d->entries, [](const struct dirent *e) -> int {
        return strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0; }, alphasort);
    if (d->count < 0) {
        delete d;
        return nullptr;
    }
    return d;
}
struct dirent *esp_port_readdir(esp_port_dir *d)
{
    if (!d || d->pos >= d->count)
        return nullptr;
    struct dirent *e = d->entries[d->pos++];
    struct stat st;
    if (e->d_type != DT_DIR && e->d_type != DT_REG && stat((d->path + "/" + e->d_name).c_str(), &st) == 0)
        e->d_type = S_ISDIR(st.st_mode) ? DT_DIR : DT_REG;
    return e;
}
int esp_port_closedir(esp_port_dir *d)
{
    if (!d)
        return -1;
    for (int i = 0; i < d->count; i++)
        free(d->entries[i]);
    free(d->entries);
    delete d;
    return 0;
}

// ---------- GPIO ----------
static std::atomic<int> gpioLevel[GPIO_NUM_MAX];
static bool pin_ok(int pin) { return pin >= 0 && pin < GPIO_NUM_MAX; }
esp_err_t gpio_config(const gpio_config_t *) { return ESP_OK; }
esp_err_t gpio_reset_pin(gpio_num_t) { return ESP_OK; }
esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{
    if (!pin_ok(pin))
        return ESP_ERR_INVALID_ARG;
    gpioLevel[pin] = level ? 1 : 0;
    return ESP_OK;
}
int gpio_get_level(gpio_num_t pin) { return pin_ok(pin) ? gpioLevel[pin].load() : 0; }
esp_err_t gpio_set_direction(gpio_num_t, gpio_mode_t) { return ESP_OK; }
esp_err_t gpio_install_isr_service(int) { return ESP_OK; }
esp_err_t gpio_isr_handler_add(gpio_num_t, gpio_isr_t, void *) { return ESP_OK; }
esp_err_t gpio_isr_handler_remove(gpio_num_t) { return ESP_OK; }
void esp_rom_gpio_pad_select_gpio(uint32_t) {}
void esp_rom_delay_us(uint32_t us) { usleep(us); }

// ---------- SNTP ----------
static std::string sntpServer;
esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *cfg) { sntpServer = cfg->server; return ESP_OK; }
bool sntp_restart(void) { return true; }
sntp_sync_status_t sntp_get_sync_status(void) { return SNTP_SYNC_STATUS_COMPLETED; }
const char *sntp_getservername(uint8_t) { return sntpServer.c_str(); }
const ip_addr_t *sntp_getserver(uint8_t) { return nullptr; }
char *ipaddr_ntoa_r(const ip_addr_t *, char *, int) { return nullptr; }

#if !defined(__GLIBC_PREREQ) || !__GLIBC_PREREQ(2, 38)
size_t strlcpy(char *dst, const char *src, size_t size)
{
    size_t len = strlen(src);
    if (size) {
        size_t n = std::min(len, size - 1);
        memcpy(dst, src, n);
        dst[n] = 0;
    }
    return len;
}
#endif
