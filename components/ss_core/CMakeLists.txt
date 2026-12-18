idf_component_register(SRCS "stream_io.c" "sta_dns.c" "ss_aead.c" "ss_stream.c" INCLUDE_DIRS "include"
                       PRIV_REQUIRES usb_gadget esp_timer mbedtls lwip esp_hw_support)
