#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include "esp_wifi.h"
#include "esp_event.h"
#include "freertos/event_groups.h"
#include "esp_netif.h"

#define EXAMPLE_ESP_WIFI_SSID      "ESP32-Config"
#define EXAMPLE_ESP_WIFI_PASS      "12345678"
#define EXAMPLE_ESP_MAX_CONN       4
#define EXAMPLE_MAXIMUM_RETRY      5
#define WIFI_CONNECT_TIMEOUT_MS    15000

#define WIFI_CONNECTED_BIT         BIT0
#define WIFI_FAIL_BIT              BIT1

void wifi_init_ap(void);
esp_err_t wifi_init_sta(const char *ssid, const char *password);
void wifi_stop_sta(void);
void wifi_stop_ap(void);
void trigger_wifi_switch(const char *ssid, const char *password);

#endif /* WIFI_MANAGER_H */