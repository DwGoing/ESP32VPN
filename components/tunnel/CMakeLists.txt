idf_component_register(SRCS "anytls.c" "wire.c" "vless.c" "reality.c" INCLUDE_DIRS "include"
                       REQUIRES subparse PRIV_REQUIRES mbedtls lwip esp_hw_support)
