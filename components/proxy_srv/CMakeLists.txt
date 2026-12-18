idf_component_register(SRCS "proxy_srv.c" "handshake.c" "rate.c" "dns_cache.c" INCLUDE_DIRS "include"
                       REQUIRES ss_core subparse esp_netif routing geoip PRIV_REQUIRES tunnel lwip usb_gadget esp_timer)
