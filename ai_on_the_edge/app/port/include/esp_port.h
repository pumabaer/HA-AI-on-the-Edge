// ESP-IDF compatibility layer: just enough of the ESP-IDF API for the unmodified
// AI-on-the-edge-device sources to compile and run on Linux.
// Every other header in this folder simply includes this one.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/param.h>
#include <sys/time.h>
#include <time.h>
#include <dirent.h>
#ifdef __cplusplus
#include <string>
#endif

#ifdef __cplusplus
extern "C" {
#endif

// ---------- version / errors ----------
#define ESP_IDF_VERSION_VAL(a, b, c) (((a) << 16) | ((b) << 8) | (c))
#define ESP_IDF_VERSION_MAJOR 5
#define ESP_IDF_VERSION_MINOR 4
#define ESP_IDF_VERSION_PATCH 0
#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL(5, 4, 0)

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_HTTP_CONNECT 0x7002
const char *esp_err_to_name(esp_err_t code);

#define ESP_ERROR_CHECK(x)                                                              \
    do {                                                                                \
        esp_err_t err_rc_ = (x);                                                        \
        if (err_rc_ != ESP_OK) {                                                        \
            fprintf(stderr, "ESP_ERROR_CHECK failed: %s (%s:%d)\n",                     \
                    esp_err_to_name(err_rc_), __FILE__, __LINE__);                      \
            abort();                                                                    \
        }                                                                               \
    } while (0)
#define ESP_ERROR_CHECK_WITHOUT_ABORT(x) (x)

#define IRAM_ATTR
#define EXT_RAM_ATTR

// ---------- logging (container log) ----------
typedef enum { ESP_LOG_NONE, ESP_LOG_ERROR, ESP_LOG_WARN, ESP_LOG_INFO, ESP_LOG_DEBUG, ESP_LOG_VERBOSE } esp_log_level_t;
void esp_port_log(esp_log_level_t level, const char *tag, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
void esp_log_level_set(const char *tag, esp_log_level_t level);
esp_log_level_t esp_log_level_get(const char *tag);
#define ESP_LOG_LEVEL(level, tag, ...) esp_port_log(level, tag, __VA_ARGS__)
#define ESP_LOGE(tag, ...) esp_port_log(ESP_LOG_ERROR, tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) esp_port_log(ESP_LOG_WARN, tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) esp_port_log(ESP_LOG_INFO, tag, __VA_ARGS__)
#define ESP_LOGD(tag, ...) esp_port_log(ESP_LOG_DEBUG, tag, __VA_ARGS__)
#define ESP_LOGV(tag, ...) esp_port_log(ESP_LOG_VERBOSE, tag, __VA_ARGS__)

// ---------- FreeRTOS ----------
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef unsigned int UBaseType_t;
typedef struct esp_port_task *TaskHandle_t;
typedef struct esp_port_queue *QueueHandle_t;
typedef void (*TaskFunction_t)(void *);
#define CONFIG_FREERTOS_HZ 1000
#define portTICK_PERIOD_MS 1
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define portMAX_DELAY 0xffffffffUL
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdFAIL 0
#define tskIDLE_PRIORITY 0
#define configMINIMAL_STACK_SIZE 1024
#define portNUM_PROCESSORS 2
#define taskYIELD() usleep(0)
void vTaskDelay(TickType_t ticks);
void vTaskDelete(TaskHandle_t task);
BaseType_t xTaskAbortDelay(TaskHandle_t task);
BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio, TaskHandle_t *out);
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio, TaskHandle_t *out, BaseType_t core);
QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize);
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
BaseType_t xQueueSendToBackFromISR(QueueHandle_t q, const void *item, BaseType_t *woken);
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q);

// ---------- heap ----------
#define MALLOC_CAP_8BIT (1 << 2)
#define MALLOC_CAP_SPIRAM (1 << 10)
#define MALLOC_CAP_INTERNAL (1 << 11)
#define MALLOC_CAP_DEFAULT (1 << 12)
#define heap_caps_malloc(size, caps) malloc(size)
#define heap_caps_calloc(n, size, caps) calloc(n, size)
#define heap_caps_realloc(p, size, caps) realloc(p, size)
#define heap_caps_free(p) free(p)
size_t heap_caps_get_free_size(uint32_t caps);
size_t heap_caps_get_largest_free_block(uint32_t caps);
size_t heap_caps_get_minimum_free_size(uint32_t caps);
esp_err_t esp_psram_init(void);
size_t esp_psram_get_size(void);

// ---------- system ----------
typedef enum {
    ESP_RST_UNKNOWN, ESP_RST_POWERON, ESP_RST_EXT, ESP_RST_SW, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT,
    ESP_RST_WDT, ESP_RST_DEEPSLEEP, ESP_RST_BROWNOUT, ESP_RST_SDIO
} esp_reset_reason_t;
esp_reset_reason_t esp_reset_reason(void);
#define ESP_PORT_EXIT_REBOOT 42 // run.sh starts the application again
void esp_restart(void) __attribute__((noreturn));
int64_t esp_timer_get_time(void);
typedef struct { int model; uint32_t features; uint16_t revision; uint8_t cores; } esp_chip_info_t;
void esp_chip_info(esp_chip_info_t *info);
typedef enum { ESP_MAC_WIFI_STA } esp_mac_type_t;
esp_err_t esp_read_mac(uint8_t *mac, esp_mac_type_t type);
esp_err_t esp_efuse_mac_get_default(uint8_t *mac);
uint16_t esp_rom_crc16_le(uint16_t crc, uint8_t const *buf, uint32_t len);
int esp_crypto_base64_encode(unsigned char *dst, size_t dlen, size_t *olen, const unsigned char *src, size_t slen);
typedef struct { int max_freq_mhz; int min_freq_mhz; bool light_sleep_enable; } esp_pm_config_t;
esp_err_t esp_pm_get_configuration(void *cfg);
esp_err_t esp_pm_configure(const void *cfg);
uint8_t temprature_sens_read(void); // sic, name of the ROM function (value in Fahrenheit)

// ---------- "SD card" (add-on config folder) ----------
#define ESP_VFS_PATH_MAX 15
typedef uint32_t DWORD;
typedef struct { uint32_t n_fatent; uint32_t csize; uint16_t ssize; } FATFS;
int f_getfree(const char *path, DWORD *nclst, FATFS **fatfs);
typedef struct { int mfg_id; int oem_id; char name[8]; int revision; int serial; int date; } sdmmc_cid_t;
typedef struct { int csd_ver; int mmc_ver; int capacity; int sector_size; int read_block_len; int card_command_class; int tr_speed; } sdmmc_csd_t;
typedef struct { sdmmc_cid_t cid; sdmmc_csd_t csd; uint32_t is_mmc : 1; } sdmmc_card_t;
bool esp_port_storage_info(sdmmc_card_t *card);

// Folder access like on a FAT formatted SD card: no "." and ".." entries, fixed order
typedef struct esp_port_dir esp_port_dir;
esp_port_dir *esp_port_opendir(const char *path);
struct dirent *esp_port_readdir(esp_port_dir *dir);
int esp_port_closedir(esp_port_dir *dir);
#ifndef ESP_PORT_IMPLEMENTATION
#define DIR esp_port_dir
#define opendir esp_port_opendir
#define readdir esp_port_readdir
#define closedir esp_port_closedir
#endif

// ---------- GPIO (kept in memory; pins remain usable through MQTT and REST) ----------
typedef enum {
    GPIO_NUM_NC = -1, GPIO_NUM_0 = 0, GPIO_NUM_1, GPIO_NUM_2, GPIO_NUM_3, GPIO_NUM_4, GPIO_NUM_5, GPIO_NUM_12 = 12,
    GPIO_NUM_13, GPIO_NUM_14, GPIO_NUM_15, GPIO_NUM_16, GPIO_NUM_17, GPIO_NUM_18, GPIO_NUM_19, GPIO_NUM_21 = 21,
    GPIO_NUM_22, GPIO_NUM_23, GPIO_NUM_25 = 25, GPIO_NUM_26, GPIO_NUM_27, GPIO_NUM_32 = 32, GPIO_NUM_33, GPIO_NUM_34,
    GPIO_NUM_35, GPIO_NUM_36, GPIO_NUM_39 = 39, GPIO_NUM_MAX
} gpio_num_t;
typedef enum { GPIO_MODE_DISABLE, GPIO_MODE_INPUT, GPIO_MODE_OUTPUT, GPIO_MODE_INPUT_OUTPUT } gpio_mode_t;
typedef enum { GPIO_PULLUP_DISABLE, GPIO_PULLUP_ENABLE } gpio_pullup_t;
typedef enum { GPIO_PULLDOWN_DISABLE, GPIO_PULLDOWN_ENABLE } gpio_pulldown_t;
typedef enum { GPIO_PULLUP_ONLY, GPIO_PULLDOWN_ONLY, GPIO_PULLUP_PULLDOWN, GPIO_FLOATING } gpio_pull_mode_t;
typedef enum { GPIO_INTR_DISABLE, GPIO_INTR_POSEDGE, GPIO_INTR_NEGEDGE, GPIO_INTR_ANYEDGE, GPIO_INTR_LOW_LEVEL, GPIO_INTR_HIGH_LEVEL } gpio_int_type_t;
typedef struct { uint64_t pin_bit_mask; gpio_mode_t mode; gpio_pullup_t pull_up_en; gpio_pulldown_t pull_down_en; gpio_int_type_t intr_type; } gpio_config_t;
typedef void (*gpio_isr_t)(void *);
#define ESP_INTR_FLAG_LOWMED 0
#define ESP_INTR_FLAG_IRAM 0
esp_err_t gpio_config(const gpio_config_t *cfg);
esp_err_t gpio_reset_pin(gpio_num_t pin);
esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level);
int gpio_get_level(gpio_num_t pin);
esp_err_t gpio_set_direction(gpio_num_t pin, gpio_mode_t mode);
esp_err_t gpio_install_isr_service(int flags);
esp_err_t gpio_isr_handler_add(gpio_num_t pin, gpio_isr_t fn, void *arg);
esp_err_t gpio_isr_handler_remove(gpio_num_t pin);
void esp_rom_gpio_pad_select_gpio(uint32_t pin);
void esp_rom_delay_us(uint32_t us);

typedef enum { LEDC_LOW_SPEED_MODE } ledc_mode_t;
typedef enum { LEDC_TIMER_0, LEDC_TIMER_1 } ledc_timer_t;
typedef enum { LEDC_CHANNEL_0, LEDC_CHANNEL_1 } ledc_channel_t;
typedef enum { LEDC_TIMER_13_BIT = 13 } ledc_timer_bit_t;
typedef enum { LEDC_AUTO_CLK } ledc_clk_cfg_t;
typedef enum { LEDC_INTR_DISABLE } ledc_intr_type_t;
typedef struct { ledc_mode_t speed_mode; ledc_timer_bit_t duty_resolution; ledc_timer_t timer_num; uint32_t freq_hz; ledc_clk_cfg_t clk_cfg; } ledc_timer_config_t;
typedef struct { int gpio_num; ledc_mode_t speed_mode; ledc_channel_t channel; ledc_intr_type_t intr_type; ledc_timer_t timer_sel; uint32_t duty; int hpoint; } ledc_channel_config_t;
static inline esp_err_t ledc_timer_config(const ledc_timer_config_t *c) { (void)c; return ESP_OK; }
static inline esp_err_t ledc_channel_config(const ledc_channel_config_t *c) { (void)c; return ESP_OK; }
static inline esp_err_t ledc_set_duty(ledc_mode_t m, ledc_channel_t c, uint32_t d) { (void)m; (void)c; (void)d; return ESP_OK; }
static inline esp_err_t ledc_update_duty(ledc_mode_t m, ledc_channel_t c) { (void)m; (void)c; return ESP_OK; }

// ---------- SNTP (the clock is maintained by the Home Assistant host) ----------
typedef enum { SNTP_SYNC_STATUS_RESET, SNTP_SYNC_STATUS_COMPLETED, SNTP_SYNC_STATUS_IN_PROGRESS } sntp_sync_status_t;
typedef struct { const char *server; void (*sync_cb)(struct timeval *tv); } esp_sntp_config_t;
typedef struct { int unused; } ip_addr_t;
#define ESP_NETIF_SNTP_DEFAULT_CONFIG(srv) { .server = (srv), .sync_cb = NULL }
esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *cfg);
bool sntp_restart(void);
sntp_sync_status_t sntp_get_sync_status(void);
const char *sntp_getservername(uint8_t idx);
const ip_addr_t *sntp_getserver(uint8_t idx);
char *ipaddr_ntoa_r(const ip_addr_t *ip, char *buf, int len);

#if !defined(__GLIBC_PREREQ) || !__GLIBC_PREREQ(2, 38)
size_t strlcpy(char *dst, const char *src, size_t size);
#endif

#ifdef __cplusplus
}
#endif
