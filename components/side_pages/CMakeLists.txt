idf_component_register(
    SRCS "side_pages.c" "channel_info.c" "data_page.c" "gauges_page.c"
         "peaks_page.c" "timer_page.c" "side_air.c" "pressure_page.c"
         "civic_page.c" "side_badges.c" "audi_page.c" "audi_lcd_assets.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES cluster_protocol dash_fonts lvgl settings_schema
             side_display esp_timer vehicle_data
    EMBED_FILES "assets/side_480_rgb565.z"
        "assets/graphite_side_480_rgb565.z"
        "assets/face_480_rgb565.z"
)
