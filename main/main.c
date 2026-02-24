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

/* WIFI */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_mac.h"

/* HTTP Server */
#include "esp_http_server.h"
#include "esp_vfs.h"
#include "esp_spiffs.h"

/* IP address functions */
#include "lwip/ip4_addr.h"
#include "lwip/inet.h"
#include "lwip/udp.h"
#include "lwip/dns.h"

#define EXAMPLE_ESP_WIFI_SSID      "ESP32-Config"
#define EXAMPLE_ESP_WIFI_PASS      "12345678"
#define EXAMPLE_ESP_MAX_CONN       4

/* FreeRTOS event group to signal when we are connected*/
static EventGroupHandle_t s_wifi_event_group;

/* The event group allows multiple bits for each event, but we only care about two events:
 * - we are connected to the AP with an IP
 * - we failed to connect after the maximum amount of retries */
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static const char *TAG = "wifi_prph_coex";

/* HTTP server handle */
static httpd_handle_t server = NULL;

/* DNS request handler */
static void dns_req_handler(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    /* Create a simple DNS response that points all domains to our IP */
    struct pbuf *response;
    u8_t *buf;
    u16_t req_len = p->len;
    u16_t resp_len = req_len + 16; /* Additional 16 bytes for answer */
    
    /* Check minimum request size */
    if (req_len < 12) {
        pbuf_free(p);
        return;
    }
    
    /* Allocate response buffer */
    response = pbuf_alloc(PBUF_TRANSPORT, resp_len, PBUF_RAM);
    if (!response) {
        pbuf_free(p);
        return;
    }
    
    buf = (u8_t *)response->payload;
    
    /* Copy request data */
    memcpy(buf, p->payload, req_len);
    
    /* Set response flags */
    buf[2] = 0x81; /* Response + Standard query */
    buf[3] = 0x80; /* No error */
    
    /* Set answer count */
    buf[6] = 0x00;
    buf[7] = 0x01;
    
    /* Add answer section */
    buf[req_len] = 0xc0;
    buf[req_len + 1] = 0x0c; /* Pointer to question name */
    buf[req_len + 2] = 0x00;
    buf[req_len + 3] = 0x01; /* Type A */
    buf[req_len + 4] = 0x00;
    buf[req_len + 5] = 0x01; /* Class IN */
    buf[req_len + 6] = 0x00;
    buf[req_len + 7] = 0x00; /* TTL high */
    buf[req_len + 8] = 0x00;
    buf[req_len + 9] = 0x3c; /* TTL low (60 seconds) */
    buf[req_len + 10] = 0x00;
    buf[req_len + 11] = 0x04; /* Data length (4 bytes) */
    buf[req_len + 12] = 192; /* IP address 192.168.4.1 */
    buf[req_len + 13] = 168;
    buf[req_len + 14] = 4;
    buf[req_len + 15] = 1;
    
    /* Send response */
    udp_sendto(pcb, response, addr, port);
    
    /* Free buffers */
    pbuf_free(response);
    pbuf_free(p);
}

/* Initialize DNS server */
static void dns_server_init(void)
{
    struct udp_pcb *dns_pcb;
    err_t err;
    
    /* Create UDP PCB */
    dns_pcb = udp_new();
    if (!dns_pcb) {
        ESP_LOGE(TAG, "Failed to create DNS server PCB");
        return;
    }
    
    /* Bind to port 53 */
    err = udp_bind(dns_pcb, IP_ADDR_ANY, 53);
    if (err != ERR_OK) {
        ESP_LOGE(TAG, "Failed to bind DNS server: %d", err);
        udp_remove(dns_pcb);
        return;
    }
    
    /* Set receive callback */
    udp_recv(dns_pcb, dns_req_handler, NULL);
    
    ESP_LOGI(TAG, "DNS server initialized on port 53");
}

static void event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STACONNECTED) {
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
    s_wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());

    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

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
    
    // Set DNS server to ESP32 itself
    esp_err_t dhcp_result = esp_netif_dhcps_option(ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &ip_info.ip, sizeof(ip_info.ip));
    if (dhcp_result != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set DNS server: %s", esp_err_to_name(dhcp_result));
    } else {
        ESP_LOGI(TAG, "DNS server set to: 192.168.4.1");
    }
    
    esp_netif_dhcps_start(ap_netif);

    ESP_LOGI(TAG, "wifi_init_ap finished. SSID:%s password:%s",
             EXAMPLE_ESP_WIFI_SSID, EXAMPLE_ESP_WIFI_PASS);
    ESP_LOGI(TAG, "AP IP address: 192.168.4.1");
    ESP_LOGI(TAG, "DNS server: 192.168.4.1");

    /* The event will not be processed after unregister */
    ESP_ERROR_CHECK(esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_AP_STAIPASSIGNED, instance_got_ip));
    ESP_ERROR_CHECK(esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, instance_any_id));
}

static esp_err_t spiffs_init(void)
{
    ESP_LOGI(TAG, "Initializing SPIFFS");
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = NULL,
        .max_files = 10,
        .format_if_mount_failed = true
    };
    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    if (ret != ESP_OK) {
        if (ret == ESP_FAIL) {
            ESP_LOGE(TAG, "Failed to mount or format filesystem");
        } else if (ret == ESP_ERR_NOT_FOUND) {
            ESP_LOGE(TAG, "Failed to find SPIFFS partition");
        } else {
            ESP_LOGE(TAG, "Failed to initialize SPIFFS: %s", esp_err_to_name(ret));
        }
        return ret;
    }
    size_t total = 0, used = 0;
    ret = esp_spiffs_info(NULL, &total, &used);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get SPIFFS info");
    } else {
        ESP_LOGI(TAG, "SPIFFS: total=%zu, used=%zu", total, used);
    }
    return ret;
}

static esp_err_t file_handler(httpd_req_t *req, const char *filename)
{
    httpd_resp_set_type(req, "text/html");
    
    char filepath[64];
    snprintf(filepath, sizeof(filepath), "/spiffs/%s", filename);
    
    FILE *file = fopen(filepath, "r");
    if (file == NULL) {
        ESP_LOGE(TAG, "Failed to open %s", filename);
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    
    char buffer[1024];
    size_t len;
    while ((len = fread(buffer, 1, sizeof(buffer), file)) > 0) {
        if (httpd_resp_send_chunk(req, buffer, len) != ESP_OK) {
            fclose(file);
            ESP_LOGE(TAG, "Failed to send file chunk");
            return ESP_FAIL;
        }
    }
    
    fclose(file);
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

static esp_err_t root_handler(httpd_req_t *req)
{
    return file_handler(req, "config.html");
}

static esp_err_t success_handler(httpd_req_t *req)
{
    return file_handler(req, "success.html");
}

static esp_err_t config_handler(httpd_req_t *req)
{
    char buffer[1024];
    size_t len = req->content_len;
    
    if (len > sizeof(buffer)) {
        httpd_resp_send_err(req, HTTPD_431_REQ_HDR_FIELDS_TOO_LARGE, "Request too large");
        return ESP_FAIL;
    }
    
    if (httpd_req_recv(req, buffer, len) != len) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request");
        return ESP_FAIL;
    }
    
    // Parse form data
    char ssid[33] = {0};
    char password[64] = {0};
    
    char *ssid_ptr = strstr(buffer, "ssid=");
    char *pass_ptr = strstr(buffer, "password=");
    
    if (ssid_ptr && pass_ptr) {
        ssid_ptr += 5;
        pass_ptr += 9;
        
        char *ssid_end = strstr(ssid_ptr, "&");
        if (ssid_end) *ssid_end = '\0';
        
        strncpy(ssid, ssid_ptr, sizeof(ssid) - 1);
        strncpy(password, pass_ptr, sizeof(password) - 1);
        
        ESP_LOGI(TAG, "Received SSID: %s", ssid);
        ESP_LOGI(TAG, "Received Password: %s", password);
        
        // Here you would typically save these credentials and attempt to connect
        // For now, redirect to success page
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "/success.html");
        httpd_resp_send(req, NULL, 0);
        return ESP_OK;
    }
    
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid form data");
    return ESP_FAIL;
}

/* Handler for Captive Portal detection URLs */
static esp_err_t captive_portal_handler(httpd_req_t *req)
{
    /* Redirect to configuration page */
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_send(req, NULL, 0);
    ESP_LOGI(TAG, "Redirected captive portal detection to /");
    return ESP_OK;
}

/* Wildcard handler for all other paths */
static esp_err_t catch_all_handler(httpd_req_t *req)
{
    char uri[128];
    /* Get the full URI path */
    strncpy(uri, req->uri, sizeof(uri) - 1);
    uri[sizeof(uri) - 1] = '\0';
    ESP_LOGI(TAG, "Catch-all handler for URI: %s", uri);
    
    /* Redirect to configuration page */
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static httpd_uri_t root_uri = {
    .uri = "/",
    .method = HTTP_GET,
    .handler = root_handler,
    .user_ctx = NULL
};

static httpd_uri_t config_uri = {
    .uri = "/config",
    .method = HTTP_POST,
    .handler = config_handler,
    .user_ctx = NULL
};

/* Captive Portal detection URLs */
static httpd_uri_t generate_204_uri = {
    .uri = "/generate_204",
    .method = HTTP_GET,
    .handler = captive_portal_handler,
    .user_ctx = NULL
};

static httpd_uri_t generate204_uri = {
    .uri = "/generate204",
    .method = HTTP_GET,
    .handler = captive_portal_handler,
    .user_ctx = NULL
};

static httpd_uri_t msftconnect_uri = {
    .uri = "/www.msftconnecttest.com/connecttest.txt",
    .method = HTTP_GET,
    .handler = captive_portal_handler,
    .user_ctx = NULL
};

static httpd_uri_t apple_captive_uri = {
    .uri = "/captive.apple.com/hotspot-detect.html",
    .method = HTTP_GET,
    .handler = captive_portal_handler,
    .user_ctx = NULL
};

static httpd_uri_t favicon_uri = {
    .uri = "/favicon.ico",
    .method = HTTP_GET,
    .handler = captive_portal_handler,
    .user_ctx = NULL
};

static httpd_uri_t success_uri = {
    .uri = "/success.html",
    .method = HTTP_GET,
    .handler = success_handler,
    .user_ctx = NULL
};

/* Catch-all handler for all other paths */
static httpd_uri_t catch_all_uri = {
    .uri = "*",
    .method = HTTP_GET,
    .handler = catch_all_handler,
    .user_ctx = NULL
};

static httpd_handle_t start_webserver(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.lru_purge_enable = true;
    
    ESP_LOGI(TAG, "Starting webserver on port: '%d'", config.server_port);
    if (httpd_start(&server, &config) == ESP_OK) {
        ESP_LOGI(TAG, "Registering URI handlers");
        httpd_register_uri_handler(server, &root_uri);
        httpd_register_uri_handler(server, &config_uri);
        httpd_register_uri_handler(server, &success_uri);
        // Captive Portal detection handlers
        httpd_register_uri_handler(server, &generate_204_uri);
        httpd_register_uri_handler(server, &generate204_uri);
        httpd_register_uri_handler(server, &msftconnect_uri);
        httpd_register_uri_handler(server, &apple_captive_uri);
        httpd_register_uri_handler(server, &favicon_uri);
        httpd_register_uri_handler(server, &catch_all_uri);
        return server;
    }
    
    ESP_LOGE(TAG, "Failed to start webserver");
    return NULL;
}

void
app_main(void)
{
    /* Initialize NVS — it is used to store PHY calibration data */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    /* Initialize SPIFFS for storing HTML files */
    ret = spiffs_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize SPIFFS");
        return;
    }

    /* Start WiFi in AP mode */
    ESP_LOGI(TAG, "ESP_WIFI_MODE_AP");
    wifi_init_ap();

    /* Start DNS server for Captive Portal */
    dns_server_init();

    /* Start web server */
    start_webserver();

    ESP_LOGI(TAG, "Setup complete. Connect to AP '%s' with password '%s' and open http://192.168.4.1 to configure WiFi.",
             EXAMPLE_ESP_WIFI_SSID, EXAMPLE_ESP_WIFI_PASS);
}
