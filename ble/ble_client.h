#ifndef H_BLE_CLIENT_
#define H_BLE_CLIENT_

#include <stdbool.h>
#include <stdint.h>
#include "nimble/ble.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_CLIENT_MAX_CONNECTIONS 1
#define BLE_CLIENT_SCAN_DURATION_MS 5000

typedef enum {
    BLE_CLIENT_STATE_IDLE,
    BLE_CLIENT_STATE_SCANNING,
    BLE_CLIENT_STATE_CONNECTING,
    BLE_CLIENT_STATE_CONNECTED,
    BLE_CLIENT_STATE_DISCOVERING,
    BLE_CLIENT_STATE_SUBSCRIBING,
    BLE_CLIENT_STATE_READY,
    BLE_CLIENT_STATE_DISCONNECTING
} ble_client_state_t;

typedef struct {
    ble_addr_t addr;
    uint16_t conn_handle;
    bool connected;
    char name[32];
} ble_client_device_t;

typedef void (*ble_client_scan_callback_t)(const ble_addr_t *addr, int8_t rssi, const uint8_t *data, uint8_t data_len);
typedef void (*ble_client_connect_callback_t)(uint16_t conn_handle, int status);
typedef void (*ble_client_disconnect_callback_t)(uint16_t conn_handle, int reason);
typedef void (*ble_client_notify_callback_t)(uint16_t conn_handle, uint16_t attr_handle, const uint8_t *data, uint16_t data_len);

int ble_client_init(void);
int ble_client_deinit(void);

int ble_client_start_scan(ble_client_scan_callback_t callback, uint16_t duration_ms);
int ble_client_stop_scan(void);

int ble_client_connect(const ble_addr_t *addr, ble_client_connect_callback_t callback);
int ble_client_disconnect(uint16_t conn_handle, ble_client_disconnect_callback_t callback);

int ble_client_discover_services(uint16_t conn_handle);
int ble_client_discover_characteristics(uint16_t conn_handle, uint16_t start_handle, uint16_t end_handle);

int ble_client_read_characteristic(uint16_t conn_handle, uint16_t attr_handle);
int ble_client_write_characteristic(uint16_t conn_handle, uint16_t attr_handle, const uint8_t *data, uint16_t data_len);
int ble_client_write_without_response(uint16_t conn_handle, uint16_t attr_handle, const uint8_t *data, uint16_t data_len);

int ble_client_subscribe_notify(uint16_t conn_handle, uint16_t attr_handle, ble_client_notify_callback_t callback);
int ble_client_unsubscribe_notify(uint16_t conn_handle, uint16_t attr_handle);

ble_client_state_t ble_client_get_state(void);
bool ble_client_is_connected(uint16_t conn_handle);

#ifdef __cplusplus
}
#endif

#endif