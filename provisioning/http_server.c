#include "http_server.h"
#include "esp_log.h"
#include "esp_vfs.h"
#include "esp_spiffs.h"
#include "esp_http_server.h"
#include "nvs_manager.h"
#include "wifi_manager.h"

static const char *TAG = "wifi_prph_coex";

static httpd_handle_t server = NULL;

esp_err_t spiffs_init(void)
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
    
    buffer[len] = '\0';
    ESP_LOGI(TAG, "Received POST data: %s", buffer);
    
    char ssid[33] = {0};
    char password[64] = {0};
    
    char *ssid_ptr = strstr(buffer, "ssid=");
    char *pass_ptr = strstr(buffer, "password=");
    
    if (ssid_ptr) {
        ssid_ptr += 5;
        
        char *ssid_end = strstr(ssid_ptr, "&");
        if (ssid_end) *ssid_end = '\0';
        
        strncpy(ssid, ssid_ptr, sizeof(ssid) - 1);
        
        if (pass_ptr) {
            pass_ptr += 9;
            char *pass_end = strstr(pass_ptr, "&");
            if (pass_end) *pass_end = '\0';
            strncpy(password, pass_ptr, sizeof(password) - 1);
        }
        
        ESP_LOGI(TAG, "Received SSID: %s", ssid);
        ESP_LOGI(TAG, "Received Password: %s", strlen(password) > 0 ? "***" : "(empty)");
        
        esp_err_t ret = save_wifi_config(ssid, password);
        if (ret != ESP_OK) {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to save config");
            return ESP_FAIL;
        }
        
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "/success.html");
        httpd_resp_send(req, NULL, 0);
        
        ESP_LOGI(TAG, "WiFi config saved, switching to STA mode to connect...");
        
        trigger_wifi_switch(ssid, password);
        
        return ESP_OK;
    }
    
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid form data");
    return ESP_FAIL;
}

static esp_err_t captive_portal_handler(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_send(req, NULL, 0);
    ESP_LOGI(TAG, "Redirected captive portal detection to /");
    return ESP_OK;
}

static esp_err_t catch_all_handler(httpd_req_t *req)
{
    char uri[128];
    strncpy(uri, req->uri, sizeof(uri) - 1);
    uri[sizeof(uri) - 1] = '\0';
    ESP_LOGI(TAG, "Catch-all handler for URI: %s", uri);
    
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

static httpd_uri_t catch_all_uri = {
    .uri = "*",
    .method = HTTP_GET,
    .handler = catch_all_handler,
    .user_ctx = NULL
};

httpd_handle_t start_webserver(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.lru_purge_enable = true;
    
    ESP_LOGI(TAG, "Starting webserver on port: '%d'", config.server_port);
    if (httpd_start(&server, &config) == ESP_OK) {
        ESP_LOGI(TAG, "Registering URI handlers");
        httpd_register_uri_handler(server, &root_uri);
        httpd_register_uri_handler(server, &config_uri);
        httpd_register_uri_handler(server, &success_uri);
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