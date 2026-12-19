idf_component_register(SRCS "probe.c" "filter.c" "geoip_ctl.c" "async_ops.c" "local_portal.c" "config_web.c" "portal.c" INCLUDE_DIRS "include"
                       REQUIRES subparse routing geoip
                       PRIV_REQUIRES tunnel proxy_srv ss_core usb_gadget esp_wifi esp_event esp_http_server esp_http_client
                                     esp_netif lwip json mbedtls littlefs esp_timer nvs_flash)
littlefs_create_partition_image(storage www FLASH_IN_PROJECT)
