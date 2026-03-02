#include "ble_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

static const char *TAG = "ble_client";

static ble_client_state_t g_client_state = BLE_CLIENT_STATE_IDLE;
static SemaphoreHandle_t g_client_sem = NULL;
static ble_client_scan_callback_t g_scan_callback = NULL;
static ble_client_connect_callback_t g_connect_callback = NULL;
static ble_client_disconnect_callback_t g_disconnect_callback = NULL;
static ble_client_notify_callback_t g_notify_callback = NULL;

static ble_client_device_t g_connected_device = {0};
static uint16_t g_current_conn_handle = BLE_HS_CONN_HANDLE_NONE;

static void ble_client_on_reset(int reason)
{
    ESP_LOGE(TAG, "Resetting state; reason=%d", reason);
}

static void ble_client_on_sync(void)
{
    ble_hs_cfg.sync_cb = NULL;
    ble_hs_cfg.reset_cb = ble_client_on_reset;
    ESP_LOGI(TAG, "BLE client synced");
}

static int ble_client_gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
        case BLE_GAP_EVENT_DISC:
            if (g_scan_callback && g_client_state == BLE_CLIENT_STATE_SCANNING) {
                g_scan_callback(&event->disc.addr, event->disc.rssi, 
                               event->disc.data, event->disc.length_data);
            }
            break;

        case BLE_GAP_EVENT_DISC_COMPLETE:
            ESP_LOGI(TAG, "Scan complete");
            g_client_state = BLE_CLIENT_STATE_IDLE;
            break;

        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) {
                ESP_LOGI(TAG, "Connected to device");
                g_client_state = BLE_CLIENT_STATE_CONNECTED;
                g_current_conn_handle = event->connect.conn_handle;
                g_connected_device.conn_handle = event->connect.conn_handle;
                g_connected_device.connected = true;
                
                if (g_connect_callback) {
                    g_connect_callback(event->connect.conn_handle, event->connect.status);
                }
            } else {
                ESP_LOGE(TAG, "Connection failed: status=%d", event->connect.status);
                g_client_state = BLE_CLIENT_STATE_IDLE;
                g_current_conn_handle = BLE_HS_CONN_HANDLE_NONE;
                
                if (g_connect_callback) {
                    g_connect_callback(BLE_HS_CONN_HANDLE_NONE, event->connect.status);
                }
            }
            break;

        case BLE_GAP_EVENT_DISCONNECT:
            ESP_LOGI(TAG, "Disconnected: reason=%d", event->disconnect.reason);
            g_client_state = BLE_CLIENT_STATE_IDLE;
            g_connected_device.connected = false;
            g_current_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            
            if (g_disconnect_callback) {
                g_disconnect_callback(g_current_conn_handle, event->disconnect.reason);
            }
            break;

        case BLE_GAP_EVENT_NOTIFY_RX:
            if (g_notify_callback) {
                g_notify_callback(event->notify_rx.conn_handle,
                                 event->notify_rx.attr_handle,
                                 event->notify_rx.om->om_data,
                                 OS_MBUF_PKTLEN(event->notify_rx.om));
            }
            break;

        case BLE_GAP_EVENT_MTU:
            ESP_LOGI(TAG, "MTU updated: conn_handle=%d, mtu=%d", 
                    event->mtu.conn_handle, event->mtu.value);
            break;

        default:
            break;
    }

    return 0;
}

static int ble_client_disc_svc_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                  const struct ble_gatt_svc *service, void *arg)
{
    switch (error->status) {
        case 0:
            ESP_LOGI(TAG, "Service discovered: start=%d, end=%d, uuid=",
                    service->start_handle, service->end_handle);
            break;

        case BLE_HS_EDONE:
            ESP_LOGI(TAG, "Service discovery complete");
            g_client_state = BLE_CLIENT_STATE_READY;
            break;

        default:
            ESP_LOGE(TAG, "Service discovery failed: status=%d", error->status);
            g_client_state = BLE_CLIENT_STATE_CONNECTED;
            break;
    }

    return 0;
}

static int ble_client_disc_chr_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                  const struct ble_gatt_chr *chr, void *arg)
{
    switch (error->status) {
        case 0:
            ESP_LOGI(TAG, "Characteristic discovered: handle=%d, val_handle=%d",
                    chr->def_handle, chr->val_handle);
            break;

        case BLE_HS_EDONE:
            ESP_LOGI(TAG, "Characteristic discovery complete");
            g_client_state = BLE_CLIENT_STATE_READY;
            break;

        default:
            ESP_LOGE(TAG, "Characteristic discovery failed: status=%d", error->status);
            g_client_state = BLE_CLIENT_STATE_CONNECTED;
            break;
    }

    return 0;
}

int ble_client_init(void)
{
    int rc;

    ESP_LOGI(TAG, "Initializing BLE client");

    if (g_client_sem == NULL) {
        g_client_sem = xSemaphoreCreateBinary();
        if (g_client_sem == NULL) {
            ESP_LOGE(TAG, "Failed to create semaphore");
            return BLE_HS_EOS;
        }
        xSemaphoreGive(g_client_sem);
    }

    ble_hs_cfg.sync_cb = ble_client_on_sync;

    rc = ble_svc_gap_device_name_set("BLE-Client");
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to set device name");
        return rc;
    }

    // Set device to be discoverable
    struct ble_gap_adv_params adv_params;
    struct ble_hs_adv_fields fields;
    
    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_DIR;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    
    memset(&fields, 0, sizeof(fields));
    fields.name = (uint8_t *)"BLE-Client";
    fields.name_len = strlen((char *)fields.name);
    fields.name_is_complete = 1;
    
    rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to set advertisement fields: %d", rc);
        return rc;
    }
    
    rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL, BLE_HS_FOREVER, 
                          &adv_params, ble_client_gap_event, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to start advertising: %d", rc);
        return rc;
    }

    ESP_LOGI(TAG, "BLE client initialized and advertising");
    return 0;
}

int ble_client_deinit(void)
{
    ESP_LOGI(TAG, "Deinitializing BLE client");
    
    // Stop advertising
    int rc = ble_gap_adv_stop();
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "Failed to stop advertising: %d", rc);
    }
    
    ble_client_stop_scan();
    
    if (g_connected_device.connected) {
        ble_client_disconnect(g_current_conn_handle, NULL);
    }

    if (g_client_sem != NULL) {
        vSemaphoreDelete(g_client_sem);
        g_client_sem = NULL;
    }

    g_client_state = BLE_CLIENT_STATE_IDLE;
    return 0;
}

int ble_client_start_scan(ble_client_scan_callback_t callback, uint16_t duration_ms)
{
    struct ble_gap_disc_params disc_params;
    int rc;

    if (g_client_state != BLE_CLIENT_STATE_IDLE && g_client_state != BLE_CLIENT_STATE_SCANNING) {
        ESP_LOGE(TAG, "Cannot start scan in current state: %d", g_client_state);
        return BLE_HS_EBUSY;
    }

    if (xSemaphoreTake(g_client_sem, pdMS_TO_TICKS(1000)) != pdTRUE) {
        ESP_LOGE(TAG, "Failed to acquire semaphore");
        return BLE_HS_EOS;
    }

    g_scan_callback = callback;
    g_client_state = BLE_CLIENT_STATE_SCANNING;

    memset(&disc_params, 0, sizeof(disc_params));
    disc_params.passive = 0;
    disc_params.itvl = 0;
    disc_params.window = 0;
    disc_params.filter_duplicates = 1;

    rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, duration_ms, &disc_params, 
                     ble_client_gap_event, NULL);
    
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to start scan: rc=%d", rc);
        g_client_state = BLE_CLIENT_STATE_IDLE;
        g_scan_callback = NULL;
        xSemaphoreGive(g_client_sem);
        return rc;
    }

    ESP_LOGI(TAG, "Scan started for %d ms", duration_ms);
    return 0;
}

int ble_client_stop_scan(void)
{
    int rc;

    if (g_client_state != BLE_CLIENT_STATE_SCANNING) {
        return 0;
    }

    rc = ble_gap_disc_cancel();
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "Failed to stop scan: rc=%d", rc);
        return rc;
    }

    g_client_state = BLE_CLIENT_STATE_IDLE;
    g_scan_callback = NULL;
    ESP_LOGI(TAG, "Scan stopped");
    return 0;
}

int ble_client_connect(const ble_addr_t *addr, ble_client_connect_callback_t callback)
{
    struct ble_gap_conn_params conn_params;
    int rc;

    if (g_client_state != BLE_CLIENT_STATE_IDLE) {
        ESP_LOGE(TAG, "Cannot connect in current state: %d", g_client_state);
        return BLE_HS_EBUSY;
    }

    g_connect_callback = callback;
    g_client_state = BLE_CLIENT_STATE_CONNECTING;

    memset(&conn_params, 0, sizeof(conn_params));
    conn_params.scan_itvl = 0x0010;
    conn_params.scan_window = 0x0010;
    conn_params.itvl_min = 0x0024;
    conn_params.itvl_max = 0x0048;
    conn_params.latency = 0;
    conn_params.supervision_timeout = 0x0048;
    conn_params.min_ce_len = 0x0010;
    conn_params.max_ce_len = 0x0030;

    rc = ble_gap_connect(BLE_OWN_ADDR_PUBLIC, addr, 0, &conn_params, 
                        ble_client_gap_event, NULL);
    
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to initiate connection: rc=%d", rc);
        g_client_state = BLE_CLIENT_STATE_IDLE;
        g_connect_callback = NULL;
        return rc;
    }

    ESP_LOGI(TAG, "Connecting to device...");
    return 0;
}

int ble_client_disconnect(uint16_t conn_handle, ble_client_disconnect_callback_t callback)
{
    int rc;

    if (!ble_client_is_connected(conn_handle)) {
        ESP_LOGE(TAG, "Not connected to device");
        return BLE_HS_ENOTCONN;
    }

    g_disconnect_callback = callback;
    g_client_state = BLE_CLIENT_STATE_DISCONNECTING;

    rc = ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to disconnect: rc=%d", rc);
        g_client_state = BLE_CLIENT_STATE_CONNECTED;
        return rc;
    }

    ESP_LOGI(TAG, "Disconnecting...");
    return 0;
}

int ble_client_discover_services(uint16_t conn_handle)
{
    int rc;

    if (!ble_client_is_connected(conn_handle)) {
        ESP_LOGE(TAG, "Not connected to device");
        return BLE_HS_ENOTCONN;
    }

    g_client_state = BLE_CLIENT_STATE_DISCOVERING;

    rc = ble_gattc_disc_all_svcs(conn_handle, ble_client_disc_svc_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to discover services: rc=%d", rc);
        g_client_state = BLE_CLIENT_STATE_CONNECTED;
        return rc;
    }

    ESP_LOGI(TAG, "Discovering services...");
    return 0;
}

int ble_client_discover_characteristics(uint16_t conn_handle, uint16_t start_handle, uint16_t end_handle)
{
    int rc;

    if (!ble_client_is_connected(conn_handle)) {
        ESP_LOGE(TAG, "Not connected to device");
        return BLE_HS_ENOTCONN;
    }

    g_client_state = BLE_CLIENT_STATE_DISCOVERING;

    rc = ble_gattc_disc_all_chrs(conn_handle, start_handle, end_handle, 
                                ble_client_disc_chr_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to discover characteristics: rc=%d", rc);
        g_client_state = BLE_CLIENT_STATE_CONNECTED;
        return rc;
    }

    ESP_LOGI(TAG, "Discovering characteristics...");
    return 0;
}

static int ble_client_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                              struct ble_gatt_attr *attr, void *arg)
{
    if (error->status == 0) {
        ESP_LOGI(TAG, "Read successful: handle=%d, len=%d", 
                attr->handle, OS_MBUF_PKTLEN(attr->om));
    } else {
        ESP_LOGE(TAG, "Read failed: status=%d", error->status);
    }
    return 0;
}

int ble_client_read_characteristic(uint16_t conn_handle, uint16_t attr_handle)
{
    int rc;

    if (!ble_client_is_connected(conn_handle)) {
        ESP_LOGE(TAG, "Not connected to device");
        return BLE_HS_ENOTCONN;
    }

    rc = ble_gattc_read(conn_handle, attr_handle, ble_client_read_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to read characteristic: rc=%d", rc);
        return rc;
    }

    ESP_LOGI(TAG, "Reading characteristic: handle=%d", attr_handle);
    return 0;
}

static int ble_client_write_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                               struct ble_gatt_attr *attr, void *arg)
{
    if (error->status == 0) {
        ESP_LOGI(TAG, "Write successful: handle=%d", attr->handle);
    } else {
        ESP_LOGE(TAG, "Write failed: status=%d", error->status);
    }
    return 0;
}

int ble_client_write_characteristic(uint16_t conn_handle, uint16_t attr_handle, 
                                    const uint8_t *data, uint16_t data_len)
{
    int rc;
    struct os_mbuf *om;

    if (!ble_client_is_connected(conn_handle)) {
        ESP_LOGE(TAG, "Not connected to device");
        return BLE_HS_ENOTCONN;
    }

    om = ble_hs_mbuf_from_flat(data, data_len);
    if (om == NULL) {
        ESP_LOGE(TAG, "Failed to allocate mbuf");
        return BLE_HS_ENOMEM;
    }

    rc = ble_gattc_write(conn_handle, attr_handle, om, ble_client_write_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to write characteristic: rc=%d", rc);
        os_mbuf_free_chain(om);
        return rc;
    }

    ESP_LOGI(TAG, "Writing characteristic: handle=%d, len=%d", attr_handle, data_len);
    return 0;
}

int ble_client_write_without_response(uint16_t conn_handle, uint16_t attr_handle,
                                      const uint8_t *data, uint16_t data_len)
{
    int rc;
    struct os_mbuf *om;

    if (!ble_client_is_connected(conn_handle)) {
        ESP_LOGE(TAG, "Not connected to device");
        return BLE_HS_ENOTCONN;
    }

    om = ble_hs_mbuf_from_flat(data, data_len);
    if (om == NULL) {
        ESP_LOGE(TAG, "Failed to allocate mbuf");
        return BLE_HS_ENOMEM;
    }

    rc = ble_gattc_write_no_rsp(conn_handle, attr_handle, om);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to write without response: rc=%d", rc);
        os_mbuf_free_chain(om);
        return rc;
    }

    ESP_LOGI(TAG, "Write without response: handle=%d, len=%d", attr_handle, data_len);
    return 0;
}

int ble_client_subscribe_notify(uint16_t conn_handle, uint16_t attr_handle, 
                                ble_client_notify_callback_t callback)
{
    int rc;
    uint16_t value[1];

    if (!ble_client_is_connected(conn_handle)) {
        ESP_LOGE(TAG, "Not connected to device");
        return BLE_HS_ENOTCONN;
    }

    g_notify_callback = callback;
    g_client_state = BLE_CLIENT_STATE_SUBSCRIBING;

    value[0] = BLE_GATT_CHR_PROP_NOTIFY;
    rc = ble_gattc_write_flat(conn_handle, attr_handle + 1, value, sizeof(value), NULL, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to subscribe: rc=%d", rc);
        g_client_state = BLE_CLIENT_STATE_CONNECTED;
        return rc;
    }

    ESP_LOGI(TAG, "Subscribed to notifications: handle=%d", attr_handle);
    g_client_state = BLE_CLIENT_STATE_READY;
    return 0;
}

int ble_client_unsubscribe_notify(uint16_t conn_handle, uint16_t attr_handle)
{
    int rc;
    uint16_t value[1];

    if (!ble_client_is_connected(conn_handle)) {
        ESP_LOGE(TAG, "Not connected to device");
        return BLE_HS_ENOTCONN;
    }

    value[0] = 0;
    rc = ble_gattc_write_flat(conn_handle, attr_handle + 1, value, sizeof(value), NULL, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to unsubscribe: rc=%d", rc);
        return rc;
    }

    ESP_LOGI(TAG, "Unsubscribed from notifications: handle=%d", attr_handle);
    return 0;
}

ble_client_state_t ble_client_get_state(void)
{
    return g_client_state;
}

bool ble_client_is_connected(uint16_t conn_handle)
{
    if (conn_handle == BLE_HS_CONN_HANDLE_NONE) {
        return false;
    }
    
    if (conn_handle == g_current_conn_handle && g_connected_device.connected) {
        return true;
    }
    
    return false;
}