#ifndef NVS_MANAGER_H
#define NVS_MANAGER_H

#include "esp_err.h"

#define NVS_NAMESPACE "wifi_config"
#define NVS_KEY_SSID "wifi_ssid"
#define NVS_KEY_PASSWORD "wifi_password"

esp_err_t save_wifi_config(const char *ssid, const char *password);
esp_err_t load_wifi_config(char *ssid, size_t ssid_len, char *password, size_t password_len);
esp_err_t clear_wifi_config(void);

#endif /* NVS_MANAGER_H */