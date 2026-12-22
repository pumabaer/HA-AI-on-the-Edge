// Replaces connect_wlan.cpp: the network connection is provided by Home Assistant
#include "connect_wlan.h"
#include "read_wlanini.h"
#include "esp_port.h"
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>

static std::string ipAddress, ssid = "Home Assistant";

int wifi_init_sta(void)
{
    struct ifaddrs *list = nullptr;
    if (getifaddrs(&list) == 0) {
        for (auto *i = list; i && ipAddress.empty(); i = i->ifa_next) {
            char buf[INET_ADDRSTRLEN];
            if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && !(i->ifa_flags & IFF_LOOPBACK) &&
                inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, buf, sizeof(buf)))
                ipAddress = buf;
        }
        freeifaddrs(list);
    }
    return ESP_OK;
}
std::string *getIPAddress() { return &ipAddress; }
std::string *getSSID() { return &ssid; }
std::string *getHostname() { return &wlan_config.hostname; }
int get_WIFI_RSSI() { return 0; } // no WLAN involved
bool getWIFIisConnected() { return true; }
void WIFIDestroy() {}
void wifiRoamByScanning(void) {}
