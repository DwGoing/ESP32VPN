idf_component_register(SRCS "main.c" INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_psram esp_netif esp_app_format nvs_flash usb_gadget esp_event
                                     esp_timer ss_core bootloader_support proxy_srv config_web ui)
if(SS_LOOP_TEST)
    target_sources(${COMPONENT_LIB} PRIVATE "../test/ss_core/loop.c")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SS_LOOP_TEST=1)
endif()
