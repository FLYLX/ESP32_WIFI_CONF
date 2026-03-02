#ifndef HTTP_SERVER_H
#define HTTP_SERVER_H

#include "esp_http_server.h"

typedef struct {
    httpd_handle_t server;
} http_server_t;

esp_err_t spiffs_init(void);
httpd_handle_t start_webserver(void);

#endif /* HTTP_SERVER_H */