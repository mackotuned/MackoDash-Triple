idf_component_register(
    SRCS "side_link.c"
    INCLUDE_DIRS "include"
    REQUIRES cluster_protocol cluster_wireless esp_timer side_pages
)
