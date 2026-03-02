// Copyright 2015-2020 The Apache Software Foundation
// Modifications Copyright 2017-2020 Espressif Systems (Shanghai) CO., LTD.
//
// Portions of this software were developed at Runtime Inc, copyright 2015.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "wifi_manager.h"
#include "nvs_manager.h"
#include "http_server.h"
#include "dns_server.h"
#include "ble_client.h"

static const char *TAG = "wifi_prph_coex";
extern char device_ip[16];

static void ble_scan_task(void *pvParameters)
{
    ESP_LOGI(TAG, "Starting BLE scan task");
    
    vTaskDelay(pdMS_TO_TICKS(2000));
    
    while (1) {
        ESP_LOGI(TAG, "Starting BLE scan for 5 seconds...");
        int ret = ble_client_start_scan(NULL, 5000);
        if (ret != 0) {
            ESP_LOGE(TAG, "Failed to start BLE scan: %d", ret);
        }
        
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}

void
app_main(void)
{
    esp_err_t ret;

    ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    ret = ble_client_init();
    if (ret != 0) {
        ESP_LOGE(TAG, "Failed to initialize BLE client");
    } else {
        ESP_LOGI(TAG, "BLE client initialized successfully");
    }

    ret = spiffs_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize SPIFFS");
        return;
    }

    char saved_ssid[33] = {0};
    char saved_password[64] = {0};
    bool has_saved_config = false;

    ret = load_wifi_config(saved_ssid, sizeof(saved_ssid), saved_password, sizeof(saved_password));
    if (ret == ESP_OK) {
        has_saved_config = true;
        ESP_LOGI(TAG, "Found saved WiFi config");
    } else {
        ESP_LOGI(TAG, "No saved WiFi config found");
    }

    ESP_LOGI(TAG, "=======================================");
    ESP_LOGI(TAG, "Starting in AP mode for 20 seconds config time");
    ESP_LOGI(TAG, "After 20s, will attempt to connect to saved WiFi");
    ESP_LOGI(TAG, "=======================================");
    
    ESP_LOGI(TAG, "ESP_WIFI_MODE_AP");
    wifi_init_ap();

    dns_server_init();

    start_webserver();

    ESP_LOGI(TAG, "Setup complete. Connect to AP '%s' with password '%s' and open http://192.168.4.1 to configure WiFi.",
             EXAMPLE_ESP_WIFI_SSID, EXAMPLE_ESP_WIFI_PASS);
    
    xTaskCreate(ble_scan_task, "ble_scan", 4096, NULL, 5, NULL);
    ESP_LOGI(TAG, "BLE scan task created");
    
    for (int i = 20; i > 0; i--) {
        ESP_LOGI(TAG, "Config time remaining: %d seconds", i);
        vTaskDelay(pdMS_TO_TICKS(1000));
        
        char check_ssid[33] = {0};
        char check_password[64] = {0};
        if (load_wifi_config(check_ssid, sizeof(check_ssid), check_password, sizeof(check_password)) == ESP_OK) {
            if (strlen(check_ssid) > 0) {
                bool is_new_config = false;
                if (!has_saved_config || strcmp(check_ssid, saved_ssid) != 0) {
                    is_new_config = true;
                }
                
                if (is_new_config) {
                    ESP_LOGI(TAG, "User has configured WiFi during config time, checking connection...");
                    
                    wifi_stop_ap();
                    ret = wifi_init_sta(check_ssid, check_password);
                    if (ret == ESP_OK) {
                        ESP_LOGI(TAG, "Successfully connected to WiFi in STA mode");
                        ESP_LOGI(TAG, "Device is now running in STA mode");
                        
                        ESP_LOGI(TAG, "Starting HTTP server in STA mode...");
                        start_webserver();
                        ESP_LOGI(TAG, "HTTP server started. You can access the device at http://%s", device_ip);
                        
                        return;
                    } else {
                        ESP_LOGW(TAG, "Failed to connect to configured WiFi, returning to AP mode");
                        wifi_init_ap();
                        dns_server_init();
                        start_webserver();
                        ESP_LOGI(TAG, "Returned to AP mode. Connect to AP '%s' with password '%s' and open http://192.168.4.1 to configure WiFi.",
                                 EXAMPLE_ESP_WIFI_SSID, EXAMPLE_ESP_WIFI_PASS);
                    }
                }
            }
        }
    }
    
    ESP_LOGI(TAG, "=======================================");
    ESP_LOGI(TAG, "Config time timeout (20s)");
    
    if (has_saved_config) {
        ESP_LOGI(TAG, "Attempting to connect to saved WiFi config...");
        
        wifi_stop_ap();
        ret = wifi_init_sta(saved_ssid, saved_password);
        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "Successfully connected to WiFi in STA mode");
            ESP_LOGI(TAG, "Device is now running in STA mode");
            
            ESP_LOGI(TAG, "Starting HTTP server in STA mode...");
            start_webserver();
            ESP_LOGI(TAG, "HTTP server started. You can access the device at http://%s", device_ip);
            
            return;
        } else {
            ESP_LOGW(TAG, "Failed to connect to saved WiFi, returning to AP mode");
            wifi_init_ap();
            dns_server_init();
            start_webserver();
            ESP_LOGI(TAG, "Returned to AP mode. Connect to AP '%s' with password '%s' and open http://192.168.4.1 to configure WiFi.",
                     EXAMPLE_ESP_WIFI_SSID, EXAMPLE_ESP_WIFI_PASS);
        }
    } else {
        ESP_LOGI(TAG, "No saved WiFi config found, remaining in AP mode");
    }
    
    ESP_LOGI(TAG, "=======================================");
}