#include "dns_server.h"
#include "esp_log.h"
#include "lwip/udp.h"
#include "lwip/ip4_addr.h"

static const char *TAG = "wifi_prph_coex";

static void dns_req_handler(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    struct pbuf *response;
    u8_t *buf;
    u16_t req_len = p->len;
    u16_t resp_len = req_len + 16;
    
    if (req_len < 12) {
        pbuf_free(p);
        return;
    }
    
    response = pbuf_alloc(PBUF_TRANSPORT, resp_len, PBUF_RAM);
    if (!response) {
        pbuf_free(p);
        return;
    }
    
    buf = (u8_t *)response->payload;
    
    memcpy(buf, p->payload, req_len);
    
    buf[2] = 0x81;
    buf[3] = 0x80;
    
    buf[6] = 0x00;
    buf[7] = 0x01;
    
    buf[req_len] = 0xc0;
    buf[req_len + 1] = 0x0c;
    buf[req_len + 2] = 0x00;
    buf[req_len + 3] = 0x01;
    buf[req_len + 4] = 0x00;
    buf[req_len + 5] = 0x01;
    buf[req_len + 6] = 0x00;
    buf[req_len + 7] = 0x00;
    buf[req_len + 8] = 0x00;
    buf[req_len + 9] = 0x3c;
    buf[req_len + 10] = 0x00;
    buf[req_len + 11] = 0x04;
    buf[req_len + 12] = 192;
    buf[req_len + 13] = 168;
    buf[req_len + 14] = 4;
    buf[req_len + 15] = 1;
    
    udp_sendto(pcb, response, addr, port);
    
    pbuf_free(response);
    pbuf_free(p);
}

void dns_server_init(void)
{
    struct udp_pcb *dns_pcb;
    err_t err;
    
    dns_pcb = udp_new();
    if (!dns_pcb) {
        ESP_LOGE(TAG, "Failed to create DNS server PCB");
        return;
    }
    
    err = udp_bind(dns_pcb, IP_ADDR_ANY, 53);
    if (err != ERR_OK) {
        ESP_LOGE(TAG, "Failed to bind DNS server: %d", err);
        udp_remove(dns_pcb);
        return;
    }
    
    udp_recv(dns_pcb, dns_req_handler, NULL);
    
    ESP_LOGI(TAG, "DNS server initialized on port 53");
}