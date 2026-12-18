idf_component_register(SRCS "usb_gadget.c" INCLUDE_DIRS "include"
                       REQUIRES esp_netif lwip PRIV_REQUIRES esp_tinyusb esp_event esp_hw_support usb)
