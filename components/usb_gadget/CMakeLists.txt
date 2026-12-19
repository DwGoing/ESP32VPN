idf_component_register(SRCS "usb_gadget.c" INCLUDE_DIRS "include"
                       REQUIRES esp_netif lwip PRIV_REQUIRES esp_tinyusb esp_event esp_hw_support usb)

# esp_tinyusb 2.4.0 compiles tinyusb_net.c only in NCM mode (upstream PR #313 = won't-do),
# so ECM/RNDIS mode loses tinyusb_net_init. Pull the wrapper source in here for that mode.
idf_component_get_property(_tu_dir espressif__esp_tinyusb COMPONENT_DIR)
if(CONFIG_TINYUSB_NET_MODE_ECM_RNDIS)
    target_sources(${COMPONENT_LIB} PRIVATE "${_tu_dir}/tinyusb_net.c")
    target_include_directories(${COMPONENT_LIB} PRIVATE "${_tu_dir}/include_private")
endif()
