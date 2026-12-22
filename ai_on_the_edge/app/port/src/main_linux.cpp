#include <pthread.h>
#include <signal.h>
#include <sys/prctl.h>
#include <curl/curl.h>
#include <mosquitto.h>
#include "esp_port.h"

extern "C" void app_main(void);

int main()
{
    signal(SIGPIPE, SIG_IGN);
    esp_timer_get_time(); // start of the uptime counter
    curl_global_init(CURL_GLOBAL_DEFAULT);
    mosquitto_lib_init();

    TaskHandle_t task;
    xTaskCreate([](void *) { app_main(); }, "app_main", 0, nullptr, 1, &task);
    while (true)
        pause();
}
