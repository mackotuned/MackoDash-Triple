idf_component_register(
    SRCS "climate_display.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl side_display
    EMBED_FILES "assets/climate_480_rgb565.z"
        "assets/graphite_climate_480_rgb565.z"
)
