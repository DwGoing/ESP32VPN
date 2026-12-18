idf_component_register(SRCS "node_list.c" "subparse_clash.c" "subparse_b64.c" INCLUDE_DIRS "include"
                       REQUIRES ss_core PRIV_REQUIRES mbedtls)
