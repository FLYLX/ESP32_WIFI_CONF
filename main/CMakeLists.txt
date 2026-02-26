idf_component_register(SRCS "dns_server.c" "http_server.c" "nvs_manager.c" "wifi_manager.c" "main.c" "gatt_svr.c"
                    INCLUDE_DIRS ".")

# SPIFFS support
set(WEB_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../spiffs_image)
if(EXISTS ${WEB_SRC_DIR})
    spiffs_create_partition_image(spiffs ${WEB_SRC_DIR} FLASH_IN_PROJECT)
endif()
