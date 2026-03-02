idf_component_register(SRCS "../provisioning/dns_server.c" "../provisioning/http_server.c" "../provisioning/nvs_manager.c" "../provisioning/wifi_manager.c" "../ble/ble_client.c" "main.c" "gatt_svr.c"
                    INCLUDE_DIRS "." "../provisioning" "../ble")

# SPIFFS support
set(WEB_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../spiffs_image)
if(EXISTS ${WEB_SRC_DIR})
    spiffs_create_partition_image(spiffs ${WEB_SRC_DIR} FLASH_IN_PROJECT)
endif()
