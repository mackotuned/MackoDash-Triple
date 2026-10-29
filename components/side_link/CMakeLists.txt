idf_component_register(
    SRCS "side_link.c"
    INCLUDE_DIRS "include"
    REQUIRES cluster_ota cluster_protocol cluster_wireless esp_http_client esp_rom esp_timer
             side_display side_pages
)
