#include "wifi_manager.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "nvs_flash.h"
#include "esp_mac.h"
#include "http_server.h"
#include "nvs_manager.h"
#include "lwip/ip4_addr.h"
#include "lwip/inet.h"

static const char *TAG = "wifi_prph_coex";

static EventGroupHandle_t s_wifi_event_group;
static bool wifi_sta_connected = false;
static int s_retry_num = 0;
static bool wifi_mode_switching = false;
static TaskHandle_t wifi_switch_task_handle = NULL;
static bool wifi_initialized = false;
static esp_netif_t *ap_netif = NULL;
static esp_netif_t *sta_netif = NULL;
char device_ip[16] = {0};

static void event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data);
static void wifi_switch_task(void *pvParameters);

static void event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_retry_num < EXAMPLE_MAXIMUM_RETRY) {
            esp_wifi_connect();
            s_retry_num++;
            ESP_LOGI(TAG, "retry to connect to the AP");
        } else {
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
        }
        ESP_LOGI(TAG, "connect to the AP fail");
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) event_data;
        sprintf(device_ip, IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "got ip:" IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "=======================================");
        ESP_LOGI(TAG, "WiFi Connected Successfully!");
        ESP_LOGI(TAG, "Device IP: " IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "Gateway: " IPSTR, IP2STR(&event->ip_info.gw));
        ESP_LOGI(TAG, "Netmask: " IPSTR, IP2STR(&event->ip_info.netmask));
        ESP_LOGI(TAG, "=======================================");
        s_retry_num = 0;
        wifi_sta_connected = true;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t* event = (wifi_event_ap_staconnected_t*) event_data;
        ESP_LOGI(TAG, "station %02x:%02x:%02x:%02x:%02x:%02x join, AID=%d",
                 event->mac[0], event->mac[1], event->mac[2],
                 event->mac[3], event->mac[4], event->mac[5],
                 event->aid);
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t* event = (wifi_event_ap_stadisconnected_t*) event_data;
        ESP_LOGI(TAG, "station %02x:%02x:%02x:%02x:%02x:%02x leave, AID=%d",
                 event->mac[0], event->mac[1], event->mac[2],
                 event->mac[3], event->mac[4], event->mac[5],
                 event->aid);
        xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_AP_STAIPASSIGNED) {
        ESP_LOGI(TAG, "AP IP address assigned");
    }
}

void wifi_init_ap(void)
{
    if (!wifi_initialized) {
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        ESP_ERROR_CHECK(esp_wifi_init(&cfg));
        wifi_initialized = true;
    }

    s_wifi_event_group = xEventGroupCreate();

    if (ap_netif == NULL) {
        ap_netif = esp_netif_create_default_wifi_ap();
    }

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_any_id));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT,
                                                        IP_EVENT_AP_STAIPASSIGNED,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_got_ip));

    wifi_config_t wifi_config = {
        .ap = {
            .ssid = EXAMPLE_ESP_WIFI_SSID,
            .password = EXAMPLE_ESP_WIFI_PASS,
            .max_connection = 4,
            .authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP) );
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config) );
    ESP_ERROR_CHECK(esp_wifi_start() );

    esp_netif_ip_info_t ip_info;
    ip4_addr_set_u32(&ip_info.ip, ipaddr_addr("192.168.4.1"));
    ip4_addr_set_u32(&ip_info.gw, ipaddr_addr("192.168.4.1"));
    ip4_addr_set_u32(&ip_info.netmask, ipaddr_addr("255.255.255.0"));
    esp_netif_dhcps_stop(ap_netif);
    esp_netif_set_ip_info(ap_netif, &ip_info);
    esp_netif_dhcps_start(ap_netif);

    ESP_LOGI(TAG, "wifi_init_ap finished. SSID:%s password:%s",
             EXAMPLE_ESP_WIFI_SSID, EXAMPLE_ESP_WIFI_PASS);
    ESP_LOGI(TAG, "AP IP address: 192.168.4.1");

    ESP_ERROR_CHECK(esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_AP_STAIPASSIGNED, instance_got_ip));
    ESP_ERROR_CHECK(esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, instance_any_id));
}

esp_err_t wifi_init_sta(const char *ssid, const char *password)
{
    s_wifi_event_group = xEventGroupCreate();
    s_retry_num = 0;
    wifi_sta_connected = false;

    if (!wifi_initialized) {
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        ESP_ERROR_CHECK(esp_wifi_init(&cfg));
        wifi_initialized = true;
    }

    if (sta_netif == NULL) {
        sta_netif = esp_netif_create_default_wifi_sta();
    }

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_any_id));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT,
                                                        IP_EVENT_STA_GOT_IP,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_got_ip));

    wifi_config_t wifi_config = {
        .sta = {
            .threshold.authmode = WIFI_AUTH_OPEN,
        },
    };
    strncpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid) - 1);
    
    ESP_LOGI(TAG, "Password check: password='%s', strlen=%zu", password ? password : "(null)", password ? strlen(password) : 0);
    
    if (password != NULL && strlen(password) > 0) {
        strncpy((char *)wifi_config.sta.password, password, sizeof(wifi_config.sta.password) - 1);
        wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
        ESP_LOGI(TAG, "Connecting to secured WiFi: %s", ssid);
    } else {
        ESP_LOGI(TAG, "Connecting to open WiFi: %s", ssid);
    }

    if (!wifi_initialized) {
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        ESP_ERROR_CHECK(esp_wifi_init(&cfg));
        wifi_initialized = true;
    }
    
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "wifi_init_sta finished connecting to SSID:%s", ssid);

    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
            WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
            pdFALSE,
            pdFALSE,
            pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_MS));

    ESP_ERROR_CHECK(esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, instance_got_ip));
    ESP_ERROR_CHECK(esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, instance_any_id));
    vEventGroupDelete(s_wifi_event_group);

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "WiFi connected successfully");
        return ESP_OK;
    } else if (bits & WIFI_FAIL_BIT) {
        ESP_LOGI(TAG, "Failed to connect to WiFi");
        return ESP_FAIL;
    } else {
        ESP_LOGI(TAG, "WiFi connection timeout after %d ms", WIFI_CONNECT_TIMEOUT_MS);
        return ESP_ERR_TIMEOUT;
    }
}

void wifi_stop_sta(void)
{
    esp_wifi_stop();
    wifi_sta_connected = false;
    ESP_LOGI(TAG, "WiFi STA stopped");
}

void wifi_stop_ap(void)
{
    esp_wifi_stop();
    ESP_LOGI(TAG, "WiFi AP stopped");
}

static void wifi_switch_task(void *pvParameters)
{
    char *ssid = (char *)pvParameters;
    char *password = ssid + 33;
    
    ESP_LOGI(TAG, "WiFi switch task started");
    
    vTaskDelay(pdMS_TO_TICKS(1000));
    
    ESP_LOGI(TAG, "Switching from AP to STA mode...");
    wifi_mode_switching = true;
    
    wifi_stop_ap();
    
    extern httpd_handle_t start_webserver(void);
    esp_err_t ret = wifi_init_sta(ssid, password);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Successfully connected to WiFi in STA mode");
        ESP_LOGI(TAG, "Device is now running in STA mode");
        
        ESP_LOGI(TAG, "Starting HTTP server in STA mode...");
        start_webserver();
        ESP_LOGI(TAG, "HTTP server started. You can access the device at http://%s", device_ip);
    } else {
        ESP_LOGW(TAG, "Failed to connect to WiFi, switching back to AP mode");
        extern esp_err_t clear_wifi_config(void);
        clear_wifi_config();
        wifi_init_ap();
    }
    
    wifi_mode_switching = false;
    wifi_switch_task_handle = NULL;
    
    free(ssid);
    
    vTaskDelete(NULL);
}

void trigger_wifi_switch(const char *ssid, const char *password)
{
    if (wifi_switch_task_handle != NULL) {
        ESP_LOGW(TAG, "WiFi switch task already running");
        return;
    }
    
    char *task_params = malloc(33 + 64);
    if (task_params == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for WiFi switch task");
        return;
    }
    
    strncpy(task_params, ssid, 32);
    task_params[32] = '\0';
    strncpy(task_params + 33, password, 63);
    task_params[33 + 63] = '\0';
    
    BaseType_t ret = xTaskCreate(wifi_switch_task, "wifi_switch", 4096, task_params, 5, &wifi_switch_task_handle);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create WiFi switch task");
        free(task_params);
    }
}